// Declared conformances (slice 6 spec, Conformance): what a struct, an enum, an impl or a built-in
// type must have to declare an interface, and who may see the method that does it.
#include "analysis/analysis.hpp"
#include "analysis/conformance.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/queries.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::TargetKind;
using nex::analysis::TypeData;
using nex::analysis::TypeKind;
using nex::analysis::TypeRef;
using nex::analysis::detail::check_conformances;
using nex::analysis::detail::conforms;
using nex::analysis::detail::Context;
using nex::analysis::detail::declare_types;
using nex::analysis::detail::declared_type;
using nex::analysis::detail::implementation;
using nex::analysis::detail::make_context;
using nex::names::SymbolId;
using nex::names::SymbolKind;

[[nodiscard]] Reported in_main(std::string code, std::uint64_t line) {
    return Reported{.code = std::move(code), .module = "main", .line = line};
}

constexpr std::string_view kClosable{"import std.fs.{File, IoError}\n"
                                     "interface Closable {\n"
                                     "    take fn close() throws(IoError)\n"
                                     "}\n"};

// A built-in type declares an interface by an impl, with the same rules as any other type: File has
// the `take fn close() throws(IoError)` that the interface asks for.
TEST(AnalysisConformance, FileIsClosable) {
    EXPECT_EQ(type_errors(std::format("{}impl Closable for File {{ }}\n", kClosable)),
              std::vector<Reported>{});
}

// The table of the built-in types has the modes of the reference: close takes its receiver.
TEST(AnalysisConformance, ABuiltInMethodWithTheWrongModeIsNX0603) {
    EXPECT_EQ(type_errors("import std.fs.{File, IoError}\n"
                          "interface C {\n"
                          "    fn close() throws(IoError)\n"
                          "}\n"
                          "impl C for File { }\n"),
              std::vector<Reported>{in_main("NX0603", 5)});
}

// One report for each method, at the name of the interface of the declaration.
TEST(AnalysisConformance, AMissingOrDifferentMethodIsNX0603OncePerMethod) {
    EXPECT_EQ(type_errors("interface I {\n"
                          "    fn a() -> u8\n"
                          "    fn b(x: u8)\n"
                          "}\n"
                          "struct P {}\n"
                          "impl I for P {\n"
                          "    fn a() -> u16 { return 0 }\n"
                          "}\n"),
              (std::vector<Reported>{in_main("NX0603", 6), in_main("NX0603", 6)}));
    // A clause on the struct, and on an enum, the same.
    EXPECT_EQ(type_errors("interface I { fn a() -> u8 }\n"
                          "struct P: I {}\n"
                          "enum E: I { one }\n"),
              (std::vector<Reported>{in_main("NX0603", 2), in_main("NX0603", 3)}));
    EXPECT_EQ(type_errors("interface I { fn a() -> u8 }\n"
                          "struct P: I {\n"
                          "    fn a() -> u8 { return 0 }\n"
                          "}\n"
                          "enum E { one }\n"
                          "impl I for E {\n"
                          "    fn a() -> u8 { return 1 }\n"
                          "}\n"),
              std::vector<Reported>{});
}

struct SignatureRow {
    std::string_view interface;  // one method of the interface I
    std::string_view method;     // one method of the impl for P
    bool conforms{};
};

// The rows put the interface on lines 2 to 4 and the impl on line 6.
[[nodiscard]] std::vector<Reported> signature_errors(const SignatureRow& row) {
    return type_errors(std::format("enum Oops {{ a }}\n"
                                   "interface I {{\n"
                                   "    {}\n"
                                   "}}\n"
                                   "struct P {{}}\n"
                                   "impl I for P {{\n"
                                   "    {}\n"
                                   "}}\n",
                                   row.interface, row.method));
}

TEST(AnalysisConformance, EachPartOfTheSignatureIsCompared) {
    constexpr std::array kRows{
        SignatureRow{.interface = "fn m()", .method = "edit fn m() {}", .conforms = false},
        SignatureRow{.interface = "fn m()", .method = "take fn m() {}", .conforms = false},
        SignatureRow{.interface = "fn m()", .method = "static fn m() {}", .conforms = false},
        SignatureRow{.interface = "static fn m()", .method = "fn m() {}", .conforms = false},
        SignatureRow{
            .interface = "fn m(x: u8)", .method = "fn m(take x: u8) {}", .conforms = false},
        SignatureRow{
            .interface = "fn m(x: u8)", .method = "fn m(edit x: u8) {}", .conforms = false},
        SignatureRow{.interface = "fn m(x: u8)", .method = "fn m(x: u16) {}", .conforms = false},
        SignatureRow{
            .interface = "fn m(x: u8)", .method = "fn m(x: u8, y: u8) {}", .conforms = false},
        SignatureRow{.interface = "fn m() -> u8", .method = "fn m() {}", .conforms = false},
        SignatureRow{.interface = "fn m() throws(Oops)", .method = "fn m() {}", .conforms = false},
        SignatureRow{
            .interface = "fn m()", .method = "fn m() throws(Oops) { throw .a }", .conforms = false},
        SignatureRow{
            .interface = "fn g<U>(x: u8)", .method = "fn g<U: Copy>(x: u8) {}", .conforms = false},
        SignatureRow{
            .interface = "fn g<U: Copy>(x: u8)", .method = "fn g<U>(x: u8) {}", .conforms = false},
        SignatureRow{.interface = "fn g<U>(x: u8)", .method = "fn g(x: u8) {}", .conforms = false},
        // A generic parameter stands for the one of the same place.
        SignatureRow{.interface = "fn m<T>(take y: T) -> T",
                     .method = "fn m<U>(take z: U) -> u8 { return 0 }",
                     .conforms = false},
        SignatureRow{.interface = "fn m<T, U>(take a: T, take b: U) -> T",
                     .method = "fn m<T, U>(take a: T, take b: U) -> U { return b }",
                     .conforms = false},
        // The same, except for what does not matter (S13).
        SignatureRow{.interface = "fn m(x: u8)", .method = "fn m(read x: u8) {}", .conforms = true},
        SignatureRow{.interface = "fn m(read x: u8)", .method = "fn m(x: u8) {}", .conforms = true},
        SignatureRow{.interface = "fn m(x: u8)", .method = "fn m(y: u8) {}", .conforms = true},
        SignatureRow{.interface = "read fn m()", .method = "fn m() {}", .conforms = true},
        SignatureRow{.interface = "fn m()", .method = "read fn m() {}", .conforms = true},
        SignatureRow{.interface = "edit fn m()", .method = "edit fn m() {}", .conforms = true},
        SignatureRow{.interface = "static fn m() -> u8",
                     .method = "static fn m() -> u8 { return 0 }",
                     .conforms = true},
        SignatureRow{.interface = "fn m() throws(Oops)",
                     .method = "fn m() throws(Oops) { throw .a }",
                     .conforms = true},
        SignatureRow{.interface = "fn m<T>(take y: T) -> T",
                     .method = "fn m<U>(take z: U) -> U { return z }",
                     .conforms = true},
        SignatureRow{.interface = "fn m<U>(x: u8) -> u8",
                     .method = "fn m<T>(x: u8) -> u8 { return x }",
                     .conforms = true},
        SignatureRow{.interface = "fn m<T: Copy>(take y: T) -> Option<T>",
                     .method = "fn m<U: Copy>(take z: U) -> Option<U> { return .some(z) }",
                     .conforms = true},
        SignatureRow{.interface = "fn m<T, U>(take a: T, take b: U) -> U",
                     .method = "fn m<A, B>(take a: A, take b: B) -> B { return b }",
                     .conforms = true},
    };
    for (const SignatureRow& row : kRows) {
        SCOPED_TRACE(std::string{row.interface} + " / " + std::string{row.method});
        EXPECT_EQ(signature_errors(row), row.conforms
                                             ? std::vector<Reported>{}
                                             : std::vector<Reported>{in_main("NX0603", 6)});
    }
}

// A built-in field satisfies no method (G5).
TEST(AnalysisConformance, AFieldSatisfiesNoMethod) {
    EXPECT_EQ(type_errors("interface L { fn len() -> usize }\n"
                          "impl L for String {}\n"
                          "impl L for str {}\n"),
              (std::vector<Reported>{in_main("NX0603", 2), in_main("NX0603", 3)}));
}

// The modes of the built-in methods: close is take.
TEST(AnalysisConformance, TheBuiltInMethodsHaveTheModesOfTheReference) {
    constexpr std::string_view kImport{"import std.fs.{File, IoError}\n"};
    EXPECT_EQ(type_errors(std::string{kImport} + "interface C { take fn close() throws(IoError) }\n"
                                                 "impl C for File {}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors(std::string{kImport} + "interface C { fn close() throws(IoError) }\n"
                                                 "impl C for File {}\n"),
              std::vector<Reported>{in_main("NX0603", 3)});
}

TEST(AnalysisConformance, ASecondDeclarationIsNX0303) {
    EXPECT_EQ(type_errors("interface I { fn a() -> u8 }\n"
                          "struct P: I {\n"
                          "    fn a() -> u8 { return 0 }\n"
                          "}\n"
                          "impl I for P {}\n"),
              std::vector<Reported>{in_main("NX0303", 5)});
    // Two impls, whatever they hold.
    EXPECT_EQ(type_errors("interface I { fn a() -> u8 }\n"
                          "struct P {\n"
                          "    fn a() -> u8 { return 0 }\n"
                          "}\n"
                          "impl I for P {}\n"
                          "impl I for P {}\n"),
              std::vector<Reported>{in_main("NX0303", 6)});
}

// The later of two declarations is the repeated one, whichever kind it is: a clause and an impl
// repeat each other, in either order.
TEST(AnalysisConformance, ARepeatDoesNotDependOnWhichKindComesFirst) {
    // The clause first, then the impl: the impl.
    EXPECT_EQ(type_errors("interface I {}\n"
                          "struct Box: I {\n"
                          "    v: u8\n"
                          "}\n"
                          "impl I for Box {}\n"),
              std::vector<Reported>{in_main("NX0303", 5)});
    // The impl first, then the clause: the clause.
    EXPECT_EQ(type_errors("interface I {}\n"
                          "impl I for Box {}\n"
                          "struct Box: I {\n"
                          "    v: u8\n"
                          "}\n"),
              std::vector<Reported>{in_main("NX0303", 3)});
}

// The same across modules, which are in the order of their paths whatever order they are given in:
// main comes before records, so the clause of records is the later one.
TEST(AnalysisConformance, ARepeatAcrossModulesDoesNotDependOnTheOrderGiven) {
    const std::vector<names_fixture::Module> modules{
        {.path = "lib", .text = "pub interface I {}\n"},
        {.path = "records",
         .text = "import lib.{I}\n"
                 "pub struct Box: I {\n"
                 "    v: u8\n"
                 "}\n"},
        {.path = "main",
         .text = "import lib.{I}\n"
                 "import records.{Box}\n"
                 "impl I for Box {}\n"}};
    const std::vector<Reported> expected{
        Reported{.code = "NX0303", .module = "records", .line = 2}};
    for (const std::array<std::size_t, 3>& order :
         {std::array<std::size_t, 3>{0, 1, 2}, std::array<std::size_t, 3>{2, 1, 0},
          std::array<std::size_t, 3>{1, 0, 2}}) {
        std::vector<names_fixture::Module> given;
        given.reserve(order.size());
        for (const std::size_t at : order) {
            given.push_back(modules[at]);
        }
        const Typed typed = type_check(std::move(given));
        EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics), expected);
    }
}

// A body of a generic type.
TEST(AnalysisConformance, AnInstanceHasWhatItsBodyHas) {
    EXPECT_EQ(type_errors("interface I { fn get() -> u8 }\n"
                          "struct Box<T>: I {\n"
                          "    v: T\n"
                          "    fn get() -> u8 { return 0 }\n"
                          "}\n"),
              std::vector<Reported>{});
}

// The module that declares the conformance judges whether the method can be seen (G4).
TEST(AnalysisConformance, PrivacyIsJudgedFromTheDeclaringModule) {
    constexpr std::string_view kLib{"pub interface Reveal {\n    fn secret() -> u32\n}\n"};
    const auto run = [&](std::string_view records, std::string_view main) {
        const Typed typed = type_check({{.path = "records", .text = std::string{records}},
                                        {.path = "lib", .text = std::string{kLib}},
                                        {.path = "main", .text = std::string{main}}});
        return names_fixture::reported_of(typed.checked, typed.analysis.diagnostics);
    };
    constexpr std::string_view kImpl{"import records.{Account}\n"
                                     "import lib.{Reveal}\n"
                                     "impl Reveal for Account { }\n"};
    // A private method of another module is NX0302, in the module of the conformance.
    EXPECT_EQ(run("pub struct Account {\n    fn secret() -> u32 { return 42 }\n}\n", kImpl),
              std::vector<Reported>{in_main("NX0302", 3)});
    // Made pub, it is clean.
    EXPECT_EQ(run("pub struct Account {\n    pub fn secret() -> u32 { return 42 }\n}\n", kImpl),
              std::vector<Reported>{});
    // Declared in its own module, a private method conforms.
    EXPECT_EQ(run("import lib.{Reveal}\n"
                  "pub struct Account {\n"
                  "    fn secret() -> u32 { return 42 }\n"
                  "}\n"
                  "impl Reveal for Account { }\n",
                  "fn f() {}\n"),
              std::vector<Reported>{});
    // A method of the impl itself is declared where the impl is.
    EXPECT_EQ(run("pub struct Account {}\n", "import records.{Account}\n"
                                             "import lib.{Reveal}\n"
                                             "impl Reveal for Account {\n"
                                             "    fn secret() -> u32 { return 1 }\n"
                                             "}\n"),
              std::vector<Reported>{});
    // A signature that differs is NX0603, not NX0302.
    EXPECT_EQ(run("pub struct Account {\n    fn secret() -> u16 { return 42 }\n}\n", kImpl),
              std::vector<Reported>{in_main("NX0603", 3)});
}

// The origin of a returned view is part of the signature (part 3 spec, Interfaces): the same
// parameter by position, or the receiver.
TEST(AnalysisConformance, AnotherOriginIsNX0603) {
    constexpr std::string_view kPick{"interface Pick {\n"
                                     "    fn pick(a: View<u8>, b: View<u8>) -> View<u8> from a\n"
                                     "}\n"
                                     "struct P: Pick {\n"};
    // The names of the parameters do not matter.
    EXPECT_EQ(type_errors(std::format(
                  "{}    fn pick(x: View<u8>, y: View<u8>) -> View<u8> from x {{ return x }}\n}}\n",
                  kPick)),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors(std::format(
                  "{}    fn pick(a: View<u8>, b: View<u8>) -> View<u8> from b {{ return b }}\n}}\n",
                  kPick)),
              std::vector<Reported>{in_main("NX0603", 4)});
    EXPECT_EQ(type_errors("struct Frame { bytes: [u8; 4] }\n"
                          "interface Body { fn body(a: View<u8>) -> View<u8> from self }\n"
                          "struct Q: Body {\n"
                          "    bytes: [u8; 4],\n"
                          "    fn body(a: View<u8>) -> View<u8> from a { return a }\n"
                          "}\n"),
              std::vector<Reported>{in_main("NX0603", 3)});
}

// A method that borrows from nothing returns static data only, which any interface allows. An
// interface with no origin promises static data to its callers, so no method may borrow.
TEST(AnalysisConformance, NoOriginConformsAndAnAddedOriginDoesNot) {
    EXPECT_EQ(type_errors("struct Config { name: [u8; 1] }\n"
                          "interface L { fn label(c: Config) -> View<u8> from c }\n"
                          "struct P: L {\n"
                          "    fn label(c: Config) -> View<u8> { return [1] }\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("struct Config { name: [u8; 1] }\n"
                          "interface L { fn label(c: Config) -> View<u8> }\n"
                          "struct P {}\n"
                          "impl L for P {\n"
                          "    fn label(c: Config) -> View<u8> from c { return c.name }\n"
                          "}\n"),
              std::vector<Reported>{in_main("NX0603", 4)});
}

// `from static` stands for any origin. Where the interface says it, the method says it too, also
// one that would borrow nothing without it (ADR 0038).
TEST(AnalysisConformance, FromStaticConformsAndIsRequired) {
    constexpr std::string_view kNamed{"interface L { fn label(c: View<u8>) -> str from c }\n"
                                      "struct P: L {\n"};
    EXPECT_EQ(
        type_errors(std::format(
            "{}    fn label(c: View<u8>) -> str from static {{ return \"p\" }}\n}}\n", kNamed)),
        std::vector<Reported>{});
    constexpr std::string_view kStatic{"interface L { static fn label() -> str from static }\n"
                                       "struct P: L {\n"};
    EXPECT_EQ(type_errors(std::format(
                  "{}    static fn label() -> str from static {{ return \"p\" }}\n}}\n", kStatic)),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors(
                  std::format("{}    static fn label() -> str {{ return \"p\" }}\n}}\n", kStatic)),
              std::vector<Reported>{in_main("NX0603", 2)});
    EXPECT_EQ(
        type_errors("interface L { fn label() -> str from static }\n"
                    "struct P: L {\n    s: [u8; 1],\n    fn label() -> str { return \"p\" }\n}\n"),
        std::vector<Reported>{in_main("NX0603", 2)});
}

// To a caller, `from static` and no origin are the same, so two constraints agree.
TEST(AnalysisConformance, FromStaticAgreesWithNoOrigin) {
    constexpr std::string_view kTwo{"interface A { static fn label() -> str from static }\n"
                                    "interface B { static fn label() -> str }\n"};
    for (const std::string_view order : {"A + B", "B + A"}) {
        EXPECT_EQ(type_errors(std::format("{}fn f<T: {}>() -> usize {{ return T.label().len }}\n",
                                          kTwo, order)),
                  std::vector<Reported>{})
            << order;
    }
}

// A built-in method that gives a view borrows its receiver.
TEST(AnalysisConformance, ABuiltInMethodBorrowsItsReceiver) {
    EXPECT_EQ(type_errors("interface Bytes { fn bytes() -> View<u8> }\n"
                          "impl Bytes for str { }\n"),
              std::vector<Reported>{});
}

// Two constraints that give one method must agree on its origin, either way round.
TEST(AnalysisConformance, TwoConstraintsWithDifferentOriginsConflict) {
    constexpr std::string_view kTwo{
        "interface A { fn pick(a: View<u8>, b: View<u8>) -> View<u8> from a }\n"
        "interface B { fn pick(a: View<u8>, b: View<u8>) -> View<u8> from b }\n"};
    EXPECT_EQ(
        type_errors(std::format(
            "{}fn f<T: A + B>(x: T, v: View<u8>) -> usize {{ return x.pick(v, v).len }}\n", kTwo)),
        std::vector<Reported>{in_main("NX0401", 3)});
}

// Two constraints that give one method must agree even where only one of them borrows.
TEST(AnalysisConformance, TwoConstraintsWhereOnlyOneBorrowsConflict) {
    constexpr std::string_view kBorrows{
        "struct Config { name: [u8; 1] }\n"
        "interface A { static fn label(c: Config) -> View<u8> from c }\n"
        "interface B { static fn label(c: Config) -> View<u8> }\n"};
    for (const std::string_view order : {"A + B", "B + A"}) {
        EXPECT_EQ(type_errors(
                      std::format("{}fn f<T: {}>(c: Config) -> usize {{ return T.label(c).len }}\n",
                                  kBorrows, order)),
                  std::vector<Reported>{in_main("NX0401", 4)})
            << order;
    }
}

// An interface with no origin promises static data, so no method that borrows implements it.
TEST(AnalysisConformance, AnOriginWhereTheInterfaceHasNoneIsNX0603) {
    EXPECT_EQ(type_errors("struct Config { name: [u8; 1] }\n"
                          "interface L { static fn label(c: Config) -> View<u8> }\n"
                          "struct P {}\n"
                          "impl L for P {\n"
                          "    static fn label(c: Config) -> View<u8> from c { return c.name }\n"
                          "}\n"),
              std::vector<Reported>{in_main("NX0603", 4)});
}

TEST(AnalysisConformance, AnotherOriginAcrossModulesIsNX0603) {
    const Typed typed = type_check(
        {{.path = "main",
          .text = "import other.{Pick}\n"
                  "struct P: Pick {\n"
                  "    fn pick(a: View<u8>, b: View<u8>) -> View<u8> from b { return b }\n"
                  "}\n"},
         {.path = "other",
          .text = "pub interface Pick {\n"
                  "    fn pick(a: View<u8>, b: View<u8>) -> View<u8> from a\n"
                  "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{in_main("NX0603", 2)});
}

// What conforms() and implementation() answer, on the declarations of a package.
class ConformanceQueries : public ::testing::Test {
protected:
    ConformanceQueries()
        : checked_(names_fixture::check_one("import std.fs.{File, IoError}\n"
                                            "interface Closable {\n"
                                            "    take fn close() throws(IoError)\n"
                                            "}\n"
                                            "interface I {\n"
                                            "    fn a() -> u8\n"
                                            "}\n"
                                            "struct P: I {\n"
                                            "    fn a() -> u8 { return 0 }\n"
                                            "}\n"
                                            "struct Q {\n"
                                            "    fn a() -> u16 { return 0 }\n"
                                            "}\n"
                                            "struct R: I {}\n"
                                            "impl Closable for File {}\n"
                                            "fn f<U: I>(take x: U) {}\n")),
          context_(make_context(checked_.map, checked_.package, checked_.resolution, {})) {}

    void SetUp() override {
        ASSERT_EQ(names_fixture::reported(checked_), std::vector<Reported>{});
        declare_types(context_);
    }

    [[nodiscard]] const names_fixture::Checked& checked() const { return checked_; }

    [[nodiscard]] Context& context() { return context_; }

    [[nodiscard]] std::optional<SymbolId> named(std::string_view name) {
        for (std::uint32_t index = 0; index < checked().resolution.symbols.size(); ++index) {
            const nex::names::Symbol& each = checked().resolution.symbols[index];
            if (each.name == name && each.module &&
                (each.kind == SymbolKind::struct_type || each.kind == SymbolKind::interface ||
                 each.kind == SymbolKind::generic_param)) {
                return SymbolId{.index = index};
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] TypeRef type_of(std::string_view name) {
        const std::optional<SymbolId> found = named(name);
        return found ? declared_type(context(), *found).value_or(TypeRef{}) : TypeRef{};
    }

private:
    names_fixture::Checked checked_;
    Context context_;
};

TEST_F(ConformanceQueries, ADeclaredTypeConforms) {
    const SymbolId interface = named("I").value_or(SymbolId{});
    EXPECT_TRUE(conforms(context(), type_of("P"), interface));
    EXPECT_FALSE(conforms(context(), type_of("Q"), interface));
    // A conformance whose method is missing (NX0603) still counts.
    EXPECT_TRUE(conforms(context(), type_of("R"), interface));
    // A broken conformance would still count; a matching method alone is no declaration.
    EXPECT_FALSE(conforms(context(), context().result.types.of(TypeKind::u8), interface));
    // A built-in type declares by an impl for that type.
    EXPECT_TRUE(conforms(context(), context().result.types.of(TypeKind::file),
                         named("Closable").value_or(SymbolId{})));
    EXPECT_FALSE(conforms(context(), context().result.types.of(TypeKind::file), interface));
}

TEST_F(ConformanceQueries, AParameterConformsByItsConstraints) {
    const SymbolId interface = named("I").value_or(SymbolId{});
    auto& types = context().result.types;
    const TypeRef parameter = types.intern(TypeData{
        .kind = TypeKind::generic_param, .arguments = {}, .length = {}, .symbol = named("U")});
    EXPECT_TRUE(conforms(context(), parameter, interface));
    EXPECT_FALSE(conforms(context(), parameter, named("Closable").value_or(SymbolId{})));
}

TEST_F(ConformanceQueries, TheImplementationIsTheMethodThatMatches) {
    const SymbolId interface = named("I").value_or(SymbolId{});
    const std::vector<SymbolId> methods = context().queries.interface_methods(interface);
    ASSERT_EQ(methods.size(), 1U);
    const std::optional<nex::analysis::Target> own =
        implementation(context(), type_of("P"), methods[0]);
    ASSERT_TRUE(own.has_value());
    EXPECT_EQ(own->kind, TargetKind::method);
    ASSERT_TRUE(own->symbol.has_value());
    EXPECT_EQ(nex::names::symbol(checked().resolution, *own->symbol).name, "a");
    // Found again, the same answer.
    const std::optional<nex::analysis::Target> again =
        implementation(context(), type_of("P"), methods[0]);
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(again->symbol, own->symbol);
    // A method with another result is none, and so is a type with none.
    EXPECT_FALSE(implementation(context(), type_of("Q"), methods[0]).has_value());
    EXPECT_FALSE(
        implementation(context(), context().result.types.of(TypeKind::u8), methods[0]).has_value());
}

TEST_F(ConformanceQueries, ABuiltInMemberImplementsAMethod) {
    const std::vector<SymbolId> methods =
        context().queries.interface_methods(named("Closable").value_or(SymbolId{}));
    ASSERT_EQ(methods.size(), 1U);
    const std::optional<nex::analysis::Target> close =
        implementation(context(), context().result.types.of(TypeKind::file), methods[0]);
    ASSERT_TRUE(close.has_value());
    EXPECT_EQ(close->kind, TargetKind::builtin_member);
    EXPECT_EQ(close->builtin_member, "close");
    EXPECT_FALSE(close->symbol.has_value());
}

// What is wrong with a part of the target is said where it is written, and not again as a method
// that the type lacks. A check of a package with such a name stops before the conformances, so the
// check is asked for here.
TEST(AnalysisConformance, ATargetWithAnErrorPartLacksNoMethod) {
    const names_fixture::Checked checked =
        names_fixture::check_one("interface I { fn a() }\n"
                                 "impl I for Option<Option<Nope>> {}\n");
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);
    check_conformances(context);
    EXPECT_TRUE(context.reports.empty());
}

// The parameters of a built-in method, their modes and its `throws` are compared as those of a
// declared one are.
TEST(AnalysisConformance, TheSignatureOfABuiltInMethodIsCompared) {
    const names_fixture::Checked checked =
        names_fixture::check_one("interface Same {\n"
                                 "    edit fn try_reserve(n: usize) throws(AllocError)\n"
                                 "}\n"
                                 "interface AnotherType {\n"
                                 "    edit fn try_reserve(n: u8) throws(AllocError)\n"
                                 "}\n"
                                 "interface AnotherMode {\n"
                                 "    edit fn try_reserve(take n: usize) throws(AllocError)\n"
                                 "}\n"
                                 "interface NoThrows {\n"
                                 "    edit fn try_reserve(n: usize)\n"
                                 "}\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);
    auto& types = context.result.types;
    const TypeRef buffer =
        types.intern(TypeData{.kind = TypeKind::buffer,
                              .arguments = types.list(std::array{types.of(TypeKind::u8)}),
                              .length = {},
                              .symbol = {}});
    const auto implements = [&](std::uint32_t interface) {
        const auto symbol = context.queries.declared(nex::names::ModuleId{}, SymbolKind::interface,
                                                     nex::InterfaceId{.index = interface});
        const std::vector<SymbolId> methods =
            context.queries.interface_methods(symbol.value_or(SymbolId{}));
        return methods.size() == 1 && implementation(context, buffer, methods.front()).has_value();
    };
    EXPECT_TRUE(implements(0));
    EXPECT_FALSE(implements(1));
    EXPECT_FALSE(implements(2));
    EXPECT_FALSE(implements(3));
}

// `get` of a Buffer gives a copy of an element. No type is Copy in a context that no walker has
// registered with, so `get` implements nothing there. `clear` gives no element out and does.
TEST(AnalysisConformance, WithoutAWalkerNoBuiltInMemberGivesAnElement) {
    const names_fixture::Checked checked =
        names_fixture::check_one("interface Reads {\n"
                                 "    fn get(i: usize) -> Option<u8>\n"
                                 "}\n"
                                 "interface Clears {\n"
                                 "    edit fn clear()\n"
                                 "}\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);
    auto& types = context.result.types;
    const TypeRef buffer =
        types.intern(TypeData{.kind = TypeKind::buffer,
                              .arguments = types.list(std::array{types.of(TypeKind::u8)}),
                              .length = {},
                              .symbol = {}});
    const auto implements = [&](std::uint32_t interface) {
        const auto symbol = context.queries.declared(nex::names::ModuleId{}, SymbolKind::interface,
                                                     nex::InterfaceId{.index = interface});
        const std::vector<SymbolId> methods =
            context.queries.interface_methods(symbol.value_or(SymbolId{}));
        return methods.size() == 1 && implementation(context, buffer, methods.front()).has_value();
    };
    EXPECT_FALSE(implements(0));
    EXPECT_TRUE(implements(1));
}

}  // namespace
