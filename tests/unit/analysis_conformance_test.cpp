// Declared conformances (slice 6 spec, Conformance): what a struct, an enum, an impl or a built-in
// type must have to declare an interface, and who may see the method that does it.
#include "analysis/analysis.hpp"
#include "analysis/conformance.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis_fixture.hpp"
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

// A built-in field, and a method that gives out an element that is not Copy, satisfy no method
// (G5).
TEST(AnalysisConformance, AFieldOrANonCopyGetSatisfiesNoMethod) {
    EXPECT_EQ(type_errors("interface L { fn len() -> usize }\n"
                          "impl L for Buffer<u8> {}\n"
                          "interface G { fn get(i: usize) -> Option<String> }\n"
                          "impl G for Buffer<String> {}\n"
                          "interface G8 { fn get(i: usize) -> Option<u8> }\n"
                          "impl G8 for Buffer<u8> {}\n"),
              (std::vector<Reported>{in_main("NX0603", 2), in_main("NX0603", 4)}));
    // The same of a view, an array and a Buffer of Copy elements.
    EXPECT_EQ(type_errors("interface G { fn get(i: usize) -> Option<u8> }\n"
                          "impl G for View<u8> {}\n"
                          "impl G for [u8; 2] {}\n"
                          "interface H { fn get(i: usize) -> Option<u16> }\n"
                          "impl H for View<u8> {}\n"),
              std::vector<Reported>{in_main("NX0603", 5)});
}

// The modes of the built-in methods: clear and try_push are edit, and the value that try_push
// stores is a take parameter.
TEST(AnalysisConformance, TheBuiltInMethodsHaveTheModesOfTheReference) {
    EXPECT_EQ(type_errors("interface C { edit fn clear() }\n"
                          "impl C for Buffer<u8> {}\n"
                          "interface P { edit fn try_push(take x: u8) throws(AllocError) }\n"
                          "impl P for Buffer<u8> {}\n"
                          "interface R { edit fn try_reserve(n: usize) throws(AllocError) }\n"
                          "impl R for Buffer<u8> {}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(
        type_errors("interface C { fn clear() }\n"
                    "impl C for Buffer<u8> {}\n"
                    "interface P { edit fn try_push(x: u8) throws(AllocError) }\n"
                    "impl P for Buffer<u8> {}\n"
                    "interface Q { edit fn try_push(take x: u16) throws(AllocError) }\n"
                    "impl Q for Buffer<u8> {}\n"),
        (std::vector<Reported>{in_main("NX0603", 2), in_main("NX0603", 4), in_main("NX0603", 6)}));
}

TEST(AnalysisConformance, ASecondDeclarationIsNX0303) {
    EXPECT_EQ(type_errors("interface I { fn a() -> u8 }\n"
                          "struct P: I {\n"
                          "    fn a() -> u8 { return 0 }\n"
                          "}\n"
                          "impl I for P {}\n"),
              std::vector<Reported>{in_main("NX0303", 5)});
    // Two impls, whatever they hold, and for an instance.
    EXPECT_EQ(type_errors("interface I { fn a() -> u8 }\n"
                          "struct P {\n"
                          "    fn a() -> u8 { return 0 }\n"
                          "}\n"
                          "impl I for P {}\n"
                          "impl I for P {}\n"
                          "struct Box<T> { v: T }\n"
                          "impl I for Box<u8> {\n"
                          "    fn a() -> u8 { return 0 }\n"
                          "}\n"
                          "impl I for Box<u8> {}\n"
                          "impl I for Box<u16> {\n"
                          "    fn a() -> u8 { return 0 }\n"
                          "}\n"),
              (std::vector<Reported>{in_main("NX0303", 6), in_main("NX0303", 11)}));
}

// The later of two declarations is the repeated one, whichever kind it is: a clause for all the
// instances of a type and an impl for one of them repeat each other, in either order.
TEST(AnalysisConformance, ARepeatDoesNotDependOnWhichKindComesFirst) {
    // The clause first, then the impl: the impl.
    EXPECT_EQ(type_errors("interface I {}\n"
                          "struct Box<T>: I {\n"
                          "    v: T\n"
                          "}\n"
                          "impl I for Box<u8> {}\n"),
              std::vector<Reported>{in_main("NX0303", 5)});
    // The impl first, then the clause: the clause.
    EXPECT_EQ(type_errors("interface I {}\n"
                          "impl I for Box<u8> {}\n"
                          "struct Box<T>: I {\n"
                          "    v: T\n"
                          "}\n"),
              std::vector<Reported>{in_main("NX0303", 3)});
    // Each declaration is reported once: the impls before the clause do not repeat each other.
    EXPECT_EQ(type_errors("interface I {}\n"
                          "impl I for Box<u8> {}\n"
                          "impl I for Box<u16> {}\n"
                          "struct Box<T>: I {\n"
                          "    v: T\n"
                          "}\n"),
              std::vector<Reported>{in_main("NX0303", 4)});
    // Impls for different instances are for different types.
    EXPECT_EQ(type_errors("interface I {}\n"
                          "struct Box<T> {\n"
                          "    v: T\n"
                          "}\n"
                          "impl I for Box<u8> {}\n"
                          "impl I for Box<u16> {}\n"),
              std::vector<Reported>{});
}

// The same across modules, which are in the order of their paths whatever order they are given in:
// main comes before records, so the clause of records is the later one.
TEST(AnalysisConformance, ARepeatAcrossModulesDoesNotDependOnTheOrderGiven) {
    const std::vector<names_fixture::Module> modules{
        {.path = "lib", .text = "pub interface I {}\n"},
        {.path = "records",
         .text = "import lib.{I}\n"
                 "pub struct Box<T>: I {\n"
                 "    v: T\n"
                 "}\n"},
        {.path = "main",
         .text = "import lib.{I}\n"
                 "import records.{Box}\n"
                 "impl I for Box<u8> {}\n"}};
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

// A method of the body, an impl for an instance, and a body of a generic type.
TEST(AnalysisConformance, AnInstanceHasWhatItsImplHas) {
    EXPECT_EQ(type_errors("interface I { fn get() -> u8 }\n"
                          "struct Box<T> { v: T }\n"
                          "impl I for Box<u8> {\n"
                          "    fn get() -> u8 { return 0 }\n"
                          "}\n"),
              std::vector<Reported>{});
    EXPECT_EQ(type_errors("interface I { fn get() -> u8 }\n"
                          "struct Box<T> { v: T }\n"
                          "impl I for Box<u8> {}\n"),
              std::vector<Reported>{in_main("NX0603", 3)});
    EXPECT_EQ(type_errors("interface I { fn get() -> u8 }\n"
                          "struct Box<T>: I {\n"
                          "    v: T\n"
                          "    fn get() -> u8 { return 0 }\n"
                          "}\n"),
              std::vector<Reported>{});
    // An impl for an array type has its methods on that array.
    EXPECT_EQ(type_errors("interface I { fn m() }\n"
                          "impl I for [u8; 2] {\n"
                          "    fn m() {}\n"
                          "}\n"
                          "impl I for [u8; 3] {}\n"),
              std::vector<Reported>{in_main("NX0603", 5)});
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
                                            "struct Box<T> { v: T }\n"
                                            "impl I for Box<u8> {\n"
                                            "    fn a() -> u8 { return 1 }\n"
                                            "}\n"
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

    [[nodiscard]] TypeRef instance(std::string_view name, TypeKind argument) {
        auto& types = context().result.types;
        const std::array arguments{types.of(argument)};
        return types.intern(TypeData{.kind = TypeKind::structure,
                                     .arguments = types.list(arguments),
                                     .length = {},
                                     .symbol = named(name)});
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
    // An impl for one instance holds for that instance only.
    EXPECT_TRUE(conforms(context(), instance("Box", TypeKind::u8), interface));
    EXPECT_FALSE(conforms(context(), instance("Box", TypeKind::u16), interface));
    EXPECT_FALSE(conforms(context(), type_of("Box"), interface));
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
    // The one of an impl for an instance is found on that instance.
    const std::optional<nex::analysis::Target> exact =
        implementation(context(), instance("Box", TypeKind::u8), methods[0]);
    ASSERT_TRUE(exact.has_value());
    EXPECT_EQ(exact->kind, TargetKind::method);
    EXPECT_NE(exact->symbol, own->symbol);
    EXPECT_FALSE(implementation(context(), instance("Box", TypeKind::u16), methods[0]).has_value());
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

}  // namespace
