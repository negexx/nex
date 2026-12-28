// A lowering for nex build (slice 10): it finds main, checks its signature and leaves the test
// blocks out. Without for_build none of this happens.
#include "ir/ir.hpp"
#include "lower/lower.hpp"
#include "lower_fixture.hpp"
#include "names_fixture.hpp"
#include "repo_root.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using lower_fixture::Made;
using lower_fixture::made;
using lower_fixture::made_one;
using lower_fixture::reports;
using lower_fixture::source_of;
using names_fixture::Module;
using nex::ir::FunctionId;
using nex::ir::verify;
using Strings = std::vector<std::string>;

[[nodiscard]] Made built(std::vector<Module> modules) {
    return made(std::move(modules), {.for_build = true});
}

[[nodiscard]] Made built_one(std::string text) {
    return made_one(std::move(text), {.for_build = true});
}

// The name of the entry; "none" where there is none.
[[nodiscard]] std::string entry_of(const Made& made) {
    const nex::ir::Module& module = made.lowered.module;
    return module.entry ? module.functions.at(module.entry->index).name : "none";
}

[[nodiscard]] Strings function_names(const Made& made) {
    Strings names;
    for (const nex::ir::Function& function : made.lowered.module.functions) {
        names.push_back(function.name);
    }
    return names;
}

// ----- A main that is right -----

TEST(LowerEntry, TheThreeSignatures) {
    const Made plain = built_one("fn helper() {}\nfn main() { helper() }\n");
    EXPECT_EQ(reports(plain), Strings{});
    EXPECT_EQ(entry_of(plain), "main.main");

    const Made status = built_one("fn helper() {}\nfn main() -> i32 { return 3 }\n");
    EXPECT_EQ(reports(status), Strings{});
    EXPECT_EQ(entry_of(status), "main.main");

    const Made failing =
        built_one("enum E { bad }\nfn helper() {}\nfn main() throws(E) { throw E.bad }\n");
    EXPECT_EQ(reports(failing), Strings{});
    EXPECT_EQ(entry_of(failing), "main.main");
}

TEST(LowerEntry, AnAliasOfI32IsAStatus) {
    const Made made = built_one("type Status = i32\nfn main() -> Status { return 0 }\n");
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(entry_of(made), "main.main");
}

TEST(LowerEntry, MainMayBeInAnyModule) {
    const Made made = built({{.path = "a", .text = "pub fn helper() {}\n"},
                             {.path = "tools.start", .text = "fn main() {}\n"}});
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(entry_of(made), "tools.start.main");
}

TEST(LowerEntry, APackageWithoutMainIsALibrary) {
    const Made made = built({{.path = "lib", .text = "pub fn f() -> i32 { return 1 }\n"}});
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(entry_of(made), "none");
    EXPECT_EQ(function_names(made), Strings{"lib.f"});
}

TEST(LowerEntry, AWrittenVoidIsNoResult) {
    for (const std::string_view text :
         {"fn main() -> void {}\n", "enum E { bad }\nfn main() -> void throws(E) { throw E.bad }\n",
          "type Nothing = void\nfn main() -> Nothing {}\n"}) {
        const Made made = built_one(std::string{text});
        EXPECT_EQ(reports(made), Strings{}) << text;
        EXPECT_EQ(entry_of(made), "main.main") << text;
    }
}

// The body reports what has no IR, and no entry is set.
TEST(LowerEntry, AnErrorTypeWithNoIrLeavesNoEntry) {
    const Made made = built_one("enum E { bad(f64) }\nfn main() throws(E) { throw E.bad(1.0) }\n");
    EXPECT_FALSE(reports(made).empty());
    EXPECT_EQ(entry_of(made), "none");
}

// ----- A main that is wrong -----

TEST(LowerEntry, AMethodNamedMainIsNoMain) {
    const std::string method = "struct S {\n    a: u8\n    fn main(x: u8) -> u8 { return x }\n}\n";
    const Made without = built_one(method);
    EXPECT_EQ(reports(without), Strings{});
    EXPECT_EQ(entry_of(without), "none");

    const Made with = built_one(method + "fn main() {}\n");
    EXPECT_EQ(reports(with), Strings{});
    EXPECT_EQ(entry_of(with), "main.main");
}

// ----- A main that is wrong -----

constexpr std::string_view kSignature{
    "NX1003 'main': `main` must be `fn main()`, `fn main() -> i32` or `fn main() throws(E)`"};

TEST(LowerEntry, AnotherSignatureIsRejected) {
    const Strings wrong{"fn main(count: u8) {}\n", "fn main() -> u8 { return 0 }\n",
                        "fn main() -> bool { return true }\n",
                        "enum E { bad }\nfn main() -> i32 throws(E) { throw E.bad }\n",
                        "enum E { bad }\nfn main() -> Result<void, E> { return .err(E.bad) }\n"};
    for (const std::string& text : wrong) {
        SCOPED_TRACE(text);
        const Made made = built_one(text);
        EXPECT_EQ(reports(made), Strings{std::string{kSignature}});
        EXPECT_EQ(entry_of(made), "none");
    }
}

// An export has no C symbol yet, on an item or on a member of a struct. A check says nothing.
TEST(LowerEntry, EachExportIsReportedForABuildOnly) {
    const std::string source = "struct S {\n    a: u8\n    @export(C)\n    pub fn f() {}\n}\n"
                               "@export(C)\npub fn g() {}\nfn main(x: u8) {}\n";
    const std::string exported = "NX1001 '@export(C)': @export is not lowered yet: a limit of this "
                                 "compiler, not a rule of the language";
    const Made made = built_one(source);
    ASSERT_EQ(reports(made).size(), 3U);
    EXPECT_EQ(reports(made)[0], exported);
    EXPECT_EQ(reports(made)[1], exported);
    EXPECT_TRUE(reports(made)[2].starts_with("NX1003"));
    EXPECT_EQ(entry_of(made), "none");
    EXPECT_EQ(reports(made_one(source)), Strings{});
}

TEST(LowerEntry, AGenericMainIsRejected) {
    const Made made = built_one("fn main<T>() {}\n");
    ASSERT_FALSE(reports(made).empty());
    EXPECT_EQ(reports(made).front(), kSignature);
    EXPECT_EQ(entry_of(made), "none");
}

// The note on a second `main`, which names the first one.
void expect_names_the_first(const Made& made, const nex::Diagnostic& diagnostic) {
    ASSERT_EQ(diagnostic.related.size(), 1U);
    const nex::RelatedLocation& first = diagnostic.related.front();
    EXPECT_EQ(first.message, "the first `main` is here");
    EXPECT_EQ(first.span.file, made.typed.checked.package.modules.front().tree.file());
    EXPECT_EQ(source_of(made, first.span), "main");
}

TEST(LowerEntry, ASecondMainIsRejectedAndNamesTheFirst) {
    const Made made = built({{.path = "a", .text = "fn main() {}\n"},
                             {.path = "b", .text = "fn main() -> i32 { return 0 }\n"},
                             {.path = "c", .text = "pub fn main(x: u8) {}\n"}});
    const std::string second = "NX1003 'main': a package has one `main`, and this is another";
    EXPECT_EQ(reports(made), (Strings{second, second}));
    EXPECT_EQ(names_fixture::reported_of(made.typed.checked, made.lowered.diagnostics),
              (std::vector<names_fixture::Reported>{{.code = "NX1003", .module = "b", .line = 1},
                                                    {.code = "NX1003", .module = "c", .line = 1}}));
    for (const nex::Diagnostic& diagnostic : made.lowered.diagnostics) {
        expect_names_the_first(made, diagnostic);
    }
    EXPECT_EQ(entry_of(made), "none");
}

TEST(LowerEntry, MainBesideALibraryModuleIsRejected) {
    const std::string beside =
        "NX1003 'main': a package with `lib.nex` is a library, and a library has no `main`";
    const Made made = built(
        {{.path = "lib", .text = "pub fn f() {}\n"}, {.path = "main", .text = "fn main() {}\n"}});
    EXPECT_EQ(reports(made), Strings{beside});
    EXPECT_EQ(entry_of(made), "none");

    const Made inside = built({{.path = "lib", .text = "fn main() {}\n"}});
    EXPECT_EQ(reports(inside), Strings{beside});

    // Only src/lib.nex is the module lib.
    const Made nested = built(
        {{.path = "a.lib", .text = "pub fn f() {}\n"}, {.path = "main", .text = "fn main() {}\n"}});
    EXPECT_EQ(reports(nested), Strings{});
    EXPECT_EQ(entry_of(nested), "main.main");
}

TEST(LowerEntry, TheLimitCountsEveryKindOfReport) {
    const std::vector<Module> modules{
        {.path = "a", .text = "fn main() {}\n"},
        {.path = "b", .text = "fn main() {}\npub fn g<T>(x: T) {}\n"}};
    const Made all = made(modules, {.for_build = true});
    ASSERT_EQ(reports(all).size(), 2U);
    EXPECT_TRUE(reports(all)[0].starts_with("NX1003 'main'"));
    EXPECT_TRUE(reports(all)[1].starts_with("NX1001 'g'"));

    const Made one = made(modules, {.max_diagnostics = 1, .for_build = true});
    ASSERT_EQ(reports(one).size(), 2U);
    EXPECT_TRUE(reports(one)[0].starts_with("NX1003 'main'"));
    EXPECT_TRUE(reports(one)[1].ends_with(" 'g': 1 further error was not reported"));
}

// ----- Test blocks -----

TEST(LowerEntry, TestBlocksAreLeftOut) {
    // A call of a generic function has no IR, which only the lowering of the test would report.
    const std::string text = "fn same<T>(x: T) {}\n"
                             "test \"a\" { same(true) }\n"
                             "fn f() {}\n"
                             "test \"b\" { f() }\n";
    const Made with = made_one(text);
    EXPECT_EQ(reports(with).size(), 2U);
    EXPECT_EQ(function_names(with), (Strings{"\"a\"", "main.f", "\"b\""}));

    const Made without = built_one(text);
    ASSERT_EQ(reports(without).size(), 1U);
    EXPECT_TRUE(reports(without).front().starts_with("NX1001 'same'"));
    EXPECT_EQ(function_names(without), Strings{"main.f"});
}

TEST(LowerEntry, ThePayloadDecoderHasNoTestFunction) {
    const std::ifstream input{nex_test::repo_root() / "tests" / "conformance" / "pass" /
                              "payload_decoder.nex"};
    std::ostringstream contents;
    contents << input.rdbuf();
    const Made made = built_one(contents.str());
    EXPECT_EQ(reports(made), Strings{});
    const std::vector<nex::ir::Function>& functions = made.lowered.module.functions;
    EXPECT_FALSE(functions.empty());
    EXPECT_TRUE(std::ranges::none_of(functions, &nex::ir::Function::test));
    EXPECT_TRUE(std::ranges::none_of(
        functions, [](const nex::ir::Function& function) { return function.blocks.empty(); }));
}

// ----- Without for_build -----

TEST(LowerEntry, OnlyABuildLooksForMain) {
    const Made made = lower_fixture::made({{.path = "a", .text = "fn main() {}\n"},
                                           {.path = "b", .text = "fn main(x: u8) {}\n"},
                                           {.path = "lib", .text = "test \"t\" {}\n"}});
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(entry_of(made), "none");
    EXPECT_EQ(function_names(made), (Strings{"a.main", "b.main", "\"t\""}));
}

// ----- The entry of a module that is verified -----

// The first message of the module once its entry is this one.
[[nodiscard]] std::string problem_with(nex::ir::Module module, std::uint32_t entry) {
    module.entry = FunctionId{.index = entry};
    const std::vector<nex::ir::Problem> found = verify(module);
    return found.empty() ? "none" : found.front().message;
}

TEST(LowerEntry, TheVerifierChecksTheEntry) {
    const Made made = made_one("enum E { bad }\n"
                               "fn nothing() {}\n"
                               "fn status() -> i32 { return 0 }\n"
                               "fn failing() throws(E) { throw E.bad }\n"
                               "fn taking(x: u8) {}\n"
                               "fn small() -> u8 { return 0 }\n"
                               "fn both() -> i32 throws(E) { throw E.bad }\n"
                               "test \"t\" {}\n");
    ASSERT_EQ(reports(made), Strings{});
    const nex::ir::Module& module = made.lowered.module;
    ASSERT_EQ(module.functions.size(), 7U);
    EXPECT_EQ(problem_with(module, 0), "none");
    EXPECT_EQ(problem_with(module, 1), "none");
    EXPECT_EQ(problem_with(module, 2), "none");
    EXPECT_EQ(problem_with(module, 3), "main.taking: the entry has a parameter");
    EXPECT_EQ(problem_with(module, 4), "main.small: the entry gives no status");
    EXPECT_EQ(problem_with(module, 5), "main.both: the entry gives no status");
    EXPECT_EQ(problem_with(module, 6), "\"t\": the entry is a test");
    EXPECT_EQ(problem_with(module, 7), "the entry is not there");
}

}  // namespace
