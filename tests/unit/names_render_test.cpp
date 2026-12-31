// The printed forms of a resolved package: the public interface and the dependency graph (slice 4,
// task 7; spec, Printed forms, and the plan's decisions D1 and D12).
#include "file_text.hpp"
#include "names/render.hpp"
#include "names_fixture.hpp"
#include "repo_root.hpp"

#include <gtest/gtest.h>

#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using names_fixture::check;
using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::Module;
using names_fixture::Reported;
using names_fixture::reported;

// The module at tests/conformance/pass/<program>/src/<path>.nex, byte for byte.
[[nodiscard]] Module corpus_module(std::string_view program, std::string_view path) {
    const auto file = nex_test::repo_root() / "tests" / "conformance" / "pass" / program / "src" /
                      std::format("{}.nex", path);
    auto text = nex_test::read_file_text(file);
    if (!text) {
        ADD_FAILURE() << "cannot read " << file.string();
        return Module{.path = std::string{path}, .text = {}};
    }
    return Module{.path = std::string{path}, .text = std::move(*text)};
}

[[nodiscard]] Checked decoder() {
    return check({corpus_module("multi_module_decoder", "decode"),
                  corpus_module("multi_module_decoder", "records")});
}

[[nodiscard]] Checked re_export() {
    return check({corpus_module("pub_import_reexport", "api"),
                  corpus_module("pub_import_reexport", "main"),
                  corpus_module("pub_import_reexport", "version")});
}

// The printed forms are for a package with no error, so both check that first.
[[nodiscard]] std::string interface_of(const Checked& checked) {
    EXPECT_EQ(reported(checked), std::vector<Reported>{});
    return nex::names::render_interface(checked.map, checked.package, checked.resolution);
}

[[nodiscard]] std::string dependencies_of(const Checked& checked) {
    EXPECT_EQ(reported(checked), std::vector<Reported>{});
    return nex::names::render_dependencies(checked.package, checked.resolution);
}

TEST(NamesRender, MultiModuleDecoderInterface) {
    EXPECT_EQ(interface_of(decoder()),
              "module decode\n"
              "module records\n"
              "  pub enum DecodeError\n"
              "    missing_length\n"
              "    truncated\n"
              "  pub fn payload(input: View<u8>) -> View<u8> throws(records.DecodeError)\n");
}

TEST(NamesRender, MultiModuleDecoderDeps) {
    EXPECT_EQ(dependencies_of(decoder()), "decode -> records\nrecords\n");
}

TEST(NamesRender, PubImportReExportInterface) {
    EXPECT_EQ(interface_of(re_export()), "module api\n"
                                         "  pub import version.{version}\n"
                                         "module main\n"
                                         "module version\n"
                                         "  pub fn version() -> u32\n");
}

TEST(NamesRender, PubImportReExportDeps) {
    EXPECT_EQ(dependencies_of(re_export()), "api -> version\nmain -> api\nversion\n");
}

TEST(NamesRender, EveryKindOfItem) {
    const Checked checked = check_one("import std.fs.{IoError}\n"
                                      "pub struct Counter {\n"
                                      "    pub count: usize\n"
                                      "    secret: u8\n"
                                      "    pub fn is_empty() -> bool {\n"
                                      "        return true\n"
                                      "    }\n"
                                      "    pub edit fn reset() {}\n"
                                      "    pub static fn make() -> Counter {\n"
                                      "        return Counter { count: 0, secret: 0 }\n"
                                      "    }\n"
                                      "    fn hidden() {}\n"
                                      "}\n"
                                      "pub enum Shape<T> {\n"
                                      "    circle(T)\n"
                                      "    square\n"
                                      "    broken(from IoError)\n"
                                      "}\n"
                                      "pub interface Show {\n"
                                      "    fn show() -> u8\n"
                                      "    take fn close() throws(IoError)\n"
                                      "}\n"
                                      "pub type Bytes = View<u8>\n"
                                      "pub const limit: usize = 4\n"
                                      "pub const other = 5\n"
                                      "pub fn copy<T: Ordered + Copy>(edit dst: Vec<u8>, take "
                                      "src: Vec<u8>, read n: T, list: [u8; 4]) -> T {\n"
                                      "    return n\n"
                                      "}\n"
                                      "pub fn pick(a: View<u8>, b: View<u8>) -> View<u8> from a {\n"
                                      "    return a\n"
                                      "}\n"
                                      "impl Show for Counter {\n"
                                      "    pub fn show() -> u8 {\n"
                                      "        return 0\n"
                                      "    }\n"
                                      "    pub take fn close() throws(IoError) {}\n"
                                      "}\n");
    EXPECT_EQ(interface_of(checked),
              "module main\n"
              "  pub struct Counter\n"
              "    pub count: usize\n"
              "    pub fn is_empty() -> bool\n"
              "    pub edit fn reset() -> void\n"
              "    pub static fn make() -> main.Counter\n"
              "  pub enum Shape<T>\n"
              "    circle(T)\n"
              "    square\n"
              "    broken(from std.fs.IoError)\n"
              "  pub interface Show\n"
              "    fn show() -> u8\n"
              "    take fn close() -> void throws(std.fs.IoError)\n"
              "  pub type Bytes = View<u8>\n"
              "  pub const limit: usize\n"
              "  pub const other\n"
              "  pub fn copy<T: Ordered + Copy>(edit dst: Vec<u8>, take src: Vec<u8>, n: T, list: "
              "[u8; 4]) -> T\n"
              "  pub fn pick(a: View<u8>, b: View<u8>) -> View<u8> from a\n"
              "  impl main.Show for main.Counter\n"
              "    pub fn show() -> u8\n"
              "    pub take fn close() -> void throws(std.fs.IoError)\n");
}

TEST(NamesRender, DepsSortListsStdAndDropsRepeats) {
    const Checked checked =
        check({Module{.path = "a", .text = "import std.fs.{File}\nimport b\nimport b.{x}\n"},
               Module{.path = "b", .text = "pub fn x() {}\n"}});
    EXPECT_EQ(dependencies_of(checked), "a -> b, std.fs\nb\n");
}

TEST(NamesRender, EmptyModulePrintsItsLineOnly) {
    const Checked checked = check({Module{.path = "empty", .text = ""}});
    EXPECT_EQ(interface_of(checked), "module empty\n");
    EXPECT_EQ(dependencies_of(checked), "empty\n");
}

TEST(NamesRender, ReExportsAreWrittenAsTheyWereImported) {
    const Checked checked =
        check({Module{.path = "lib", .text = "pub fn one() {}\npub fn two() {}\n"},
               Module{.path = "main",
                      .text = "pub import lib\n"
                              "pub import std.fs as files\n"
                              "pub import lib.{one, two as second}\n"}});
    EXPECT_EQ(interface_of(checked), "module lib\n"
                                     "  pub fn one() -> void\n"
                                     "  pub fn two() -> void\n"
                                     "module main\n"
                                     "  pub import lib\n"
                                     "  pub import std.fs as files\n"
                                     "  pub import lib.{one, two as second}\n");
}

// A type is spelled from what its path resolved to, not from how it was written. A constraint that
// names no interface is left to a later slice, so it stays as written.
TEST(NamesRender, TypesAreSpelledByWhatTheyName) {
    const Checked checked =
        check({Module{.path = "main",
                      .text = "import shapes\n"
                              "import shapes.{Pair as Two}\n"
                              "import std.fs\n"
                              "import std.fs.{File as Handle}\n"
                              "pub struct Holder<T: shapes.Named>: shapes.Named {\n"
                              "    pub pair: Two<Option<T>, [Handle; 2 + 2]>\n"
                              "    pub id: shapes.Id\n"
                              "    pub file: fs.File\n"
                              "    bytes: View<u8>\n"
                              "    pub fn view() -> View<u8> from self {\n"
                              "        return self.bytes\n"
                              "    }\n"
                              "}\n"
                              "pub enum Pick: shapes.Named {\n"
                              "    two(shapes.Id, View<Holder<u8>>)\n"
                              "}\n"
                              "pub fn odd<U: u8, V>(value: U) {}\n"},
               Module{.path = "shapes",
                      .text = "pub struct Pair<A, B> {\n"
                              "    pub left: A\n"
                              "    pub right: B\n"
                              "}\n"
                              "pub interface Named {}\n"
                              "pub type Id = u32\n"}});
    EXPECT_EQ(interface_of(checked), "module main\n"
                                     "  pub struct Holder<T: shapes.Named>: shapes.Named\n"
                                     "    pub pair: shapes.Pair<Option<T>, [std.fs.File; 2 + 2]>\n"
                                     "    pub id: shapes.Id\n"
                                     "    pub file: std.fs.File\n"
                                     "    pub fn view() -> View<u8> from self\n"
                                     "  pub enum Pick: shapes.Named\n"
                                     "    two(shapes.Id, View<main.Holder<u8>>)\n"
                                     "  pub fn odd<U: u8, V>(value: U) -> void\n"
                                     "module shapes\n"
                                     "  pub struct Pair<A, B>\n"
                                     "    pub left: A\n"
                                     "    pub right: B\n"
                                     "  pub interface Named\n"
                                     "  pub type Id = u32\n");
}

// The target of an impl is the type that gets the methods, so aliases are followed to decide
// whether it is public. It is written by the name in the impl.
TEST(NamesRender, ImplsNeedAPublicInterfaceAndTarget) {
    const Checked checked = check_one("pub interface Show {}\n"
                                      "interface Quiet {}\n"
                                      "pub struct Open {}\n"
                                      "struct Closed {}\n"
                                      "type Local = Open\n"
                                      "pub type Shown = Closed\n"
                                      "impl Show for Closed {}\n"
                                      "impl Quiet for Open {}\n"
                                      "impl Show for Open {\n"
                                      "    fn helper() {}\n"
                                      "    pub fn show() {}\n"
                                      "}\n"
                                      "impl Show for u8 {}\n"
                                      "impl Copy for [u8; 4] {}\n"
                                      "impl Show for Local {}\n"
                                      "impl Show for Shown {}\n");
    EXPECT_EQ(interface_of(checked), "module main\n"
                                     "  pub interface Show\n"
                                     "  pub struct Open\n"
                                     "  pub type Shown = main.Closed\n"
                                     "  impl main.Show for main.Open\n"
                                     "    pub fn show() -> void\n"
                                     "  impl main.Show for u8\n"
                                     "  impl Copy for [u8; 4]\n"
                                     "  impl main.Show for main.Local\n");
}

// The aliases of another module are followed to decide whether an impl is public: the alias may be
// public and the type private, or the other way round.
TEST(NamesRender, ImplsThroughAliasesOfAnotherModuleFollowThemToTheirTypes) {
    const Checked checked = check({Module{.path = "a",
                                          .text = "pub struct Open {}\n"
                                                  "struct Closed {}\n"
                                                  "pub type ToOpen = Open\n"
                                                  "pub type ToClosed = Closed\n"
                                                  "pub interface Show {}\n"},
                                   Module{.path = "b",
                                          .text = "import a\n"
                                                  "import a.{ToOpen, ToClosed, Show}\n"
                                                  "interface Quiet {}\n"
                                                  "impl Show for ToOpen {}\n"
                                                  "impl Show for ToClosed {}\n"
                                                  "impl Quiet for ToOpen {}\n"
                                                  "impl a.Show for a.ToOpen {}\n"}});
    EXPECT_EQ(interface_of(checked), "module a\n"
                                     "  pub struct Open\n"
                                     "  pub type ToOpen = a.Open\n"
                                     "  pub type ToClosed = a.Closed\n"
                                     "  pub interface Show\n"
                                     "module b\n"
                                     "  impl a.Show for a.ToOpen\n"
                                     "  impl a.Show for a.ToOpen\n");
}

}  // namespace
