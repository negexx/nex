// What crosses a module boundary (ADR 0041): NX0307, the impl edges of --emit=deps and the checked
// interface.
#include "analysis/analysis.hpp"
#include "analysis_fixture.hpp"
#include "names/render.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::Typed;
using names_fixture::Module;
using names_fixture::Reported;

[[nodiscard]] std::vector<Reported> errors_of(std::string main_text) {
    return analysis_fixture::type_errors(std::move(main_text));
}

[[nodiscard]] std::vector<Reported> at_lines(std::initializer_list<std::uint64_t> lines) {
    std::vector<Reported> expected;
    for (const std::uint64_t line : lines) {
        expected.push_back(Reported{.code = "NX0307", .module = "main", .line = line});
    }
    return expected;
}

// ----- NX0307 -----

TEST(BoundaryPublicSignatures, PrivateTypeInParameterResultAndThrows) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "enum Bad { x }\n"
                        "pub fn take_one(h: Hidden) {}\n"
                        "pub fn make() -> Hidden { return Hidden { n: 1 } }\n"
                        "pub fn fail() -> u32 throws(Bad) { throw .x }\n"),
              at_lines({3, 4, 5}));
}

TEST(BoundaryPublicSignatures, APublicEnumMethodIsChecked) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "pub enum E {\n"
                        "    a,\n"
                        "    pub fn make() -> Hidden { return Hidden { n: 1 } }\n"
                        "    fn keep() -> Hidden { return Hidden { n: 1 } }\n"
                        "}\n"),
              at_lines({4}));
}

TEST(BoundaryPublicSignatures, PrivateSignaturesMayNamePrivateTypes) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "fn make() -> Hidden { return Hidden { n: 1 } }\n"),
              at_lines({}));
}

TEST(BoundaryPublicSignatures, AliasMakesAStructNameable) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "pub type Token = Hidden\n"
                        "pub fn make() -> Hidden { return Hidden { n: 1 } }\n"),
              at_lines({}));
}

TEST(BoundaryPublicSignatures, AliasThroughAPrivateAliasCounts) {
    EXPECT_EQ(errors_of("enum Hidden { x }\n"
                        "type Middle = Hidden\n"
                        "pub type Token = Middle\n"
                        "pub fn make() -> Middle { return .x }\n"),
              at_lines({}));
}

TEST(BoundaryPublicSignatures, PrivateAliasDoesNotMakeANameableType) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "type Token = Hidden\n"
                        "pub fn make() -> Token { return Hidden { n: 1 } }\n"),
              at_lines({3}));
}

TEST(BoundaryPublicSignatures, AliasCoversExactlyTheTypeWritten) {
    EXPECT_EQ(errors_of("struct Box<T> { item: T }\n"
                        "pub type Byte = Box<u8>\n"
                        "pub fn ok(b: Box<u8>) {}\n"
                        "pub fn no(b: Box<u16>) {}\n"),
              at_lines({4}));
}

TEST(BoundaryPublicSignatures, ArgumentsOfTypesAreChecked) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "pub fn a(h: Option<Hidden>) {}\n"
                        "pub fn b(h: [Hidden; 2]) {}\n"
                        "pub type C = Option<Hidden>\n"),
              at_lines({2, 3, 4}));
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "pub const d: Hidden = Hidden { n: 1 }\n"),
              at_lines({2}));
}

TEST(BoundaryPublicSignatures, InferredTypeOfAPublicConstant) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "pub const d = Hidden { n: 1 }\n"),
              at_lines({2}));
}

TEST(BoundaryPublicSignatures, FieldsMethodsAndCasesOfNameableTypes) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "pub struct S {\n"
                        "    pub a: Hidden,\n"
                        "    b: Hidden,\n"
                        "    pub fn h() -> Hidden { return self.a }\n"
                        "    fn i() -> Hidden { return self.a }\n"
                        "}\n"
                        "pub enum E { one(Hidden) }\n"),
              at_lines({3, 5, 8}));
}

TEST(BoundaryPublicSignatures, MembersOfAnAliasedPrivateTypeAreCovered) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "struct Shown {\n"
                        "    pub a: Hidden,\n"
                        "    pub fn same(other: Shown) -> u32 { return 0 }\n"
                        "}\n"
                        "pub type Token = Shown\n"),
              at_lines({3}));
}

TEST(BoundaryPublicSignatures, MembersOfAPrivateTypeAreNotCovered) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "struct S { pub a: Hidden }\n"),
              at_lines({}));
}

TEST(BoundaryPublicSignatures, ConstraintsConformancesAndImpls) {
    EXPECT_EQ(errors_of("interface Secret { fn get() -> u32 }\n"
                        "pub fn f<T: Secret>(t: T) {}\n"
                        "pub struct S: Secret { pub fn get() -> u32 { return 0 } }\n"
                        "pub struct U { n: u32 }\n"
                        "impl Secret for U { pub fn get() -> u32 { return 0 } }\n"),
              at_lines({2, 3}));
}

TEST(BoundaryPublicSignatures, SignaturesOfAPublicInterfaceAndOfImplMethods) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "pub interface Make { fn make() -> Hidden }\n"
                        "pub struct S { n: u32 }\n"
                        "pub interface Other { fn other() -> u32 }\n"
                        "impl Other for S {\n"
                        "    pub fn other() -> u32 { return 0 }\n"
                        "    pub fn extra() -> Hidden { return Hidden { n: 1 } }\n"
                        "}\n"),
              at_lines({2, 7}));
}

TEST(BoundaryPublicSignatures, GenericParametersAndBuiltinsAreNameable) {
    EXPECT_EQ(errors_of("pub struct S<T: Copy> {\n"
                        "    pub a: T,\n"
                        "    pub fn get() -> T { return self.a }\n"
                        "}\n"
                        "pub fn f<T>(t: View<T>) -> Option<u8> { return .none }\n"),
              at_lines({}));
}

TEST(BoundaryPublicSignatures, ARejectedSignatureStopsBeforeTheBodies) {
    constexpr std::string_view kBody{"fn g() { let x: u8 = true }\n"};
    for (const std::string_view signature :
         {"pub fn f(h: Hidden) {}\n", "pub struct S { pub h: Hidden }\n",
          "pub type C = Option<Hidden>\n"}) {
        EXPECT_EQ(errors_of(std::format("struct Hidden {{ n: u32 }}\n{}{}", signature, kBody)),
                  at_lines({2}))
            << signature;
    }
}

TEST(BoundaryPublicSignatures, NoPublicConstantIsCheckedAfterARejectedSignature) {
    // The length types the constant although the signatures are rejected.
    EXPECT_EQ(errors_of("struct Hidden { n: usize }\n"
                        "pub const h: Hidden = Hidden { n: 1 }\n"
                        "pub fn f(a: [u8; h.n]) {}\n"
                        "pub fn g(x: Hidden) {}\n"),
              at_lines({4}));
}

TEST(BoundaryPublicSignatures, CasesOfAPrivateEnumBehindAnAliasAreNotChecked) {
    EXPECT_EQ(errors_of("struct Hidden { n: u32 }\n"
                        "enum E { one(Hidden) }\n"
                        "pub type Token = E\n"),
              at_lines({}));
    // Its cases are private, so that a caller reaches no payload.
    const Typed typed = type_check(
        {{.path = "lib",
          .text = "struct Hidden { n: u32 }\nenum E { one(Hidden) }\npub type Token = E\n"},
         {.path = "main",
          .text = "import lib.{Token}\n"
                  "fn f(t: Token) {\n"
                  "    match t { .one(_) => {} }\n"
                  "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0302", .module = "main", .line = 3}}));
}

TEST(BoundaryPublicSignatures, ConstraintsOfAPrivateGenericBehindAnAliasAreNotChecked) {
    EXPECT_EQ(errors_of("interface Secret { fn get() -> u32 }\n"
                        "impl Secret for u8 { pub fn get() -> u32 { return 0 } }\n"
                        "struct Hidden<T: Secret> { item: T }\n"
                        "pub type Token = Hidden<u8>\n"),
              at_lines({}));
}

// ----- impl edges of --emit=deps -----

[[nodiscard]] std::string deps_of(std::vector<Module> modules) {
    const Typed typed = type_check(std::move(modules));
    EXPECT_TRUE(typed.analysis.diagnostics.empty());
    return nex::names::render_dependencies(typed.checked.package, typed.checked.resolution,
                                           typed.analysis.impl_edges);
}

[[nodiscard]] Module shape_module() {
    return {.path = "shape",
            .text = "pub struct Shape { pub w: u32 }\n"
                    "pub fn make() -> Shape { return Shape { w: 3 } }\n"};
}

[[nodiscard]] Module extra_module() {
    return {.path = "zextra",
            .text = "import shape.{Shape}\n"
                    "pub interface Area { fn area() -> u32 }\n"
                    "impl Area for Shape { pub fn area() -> u32 { return self.w } }\n"};
}

TEST(BoundaryImplEdges, ACallOfAnImplMethodAddsTheProvider) {
    EXPECT_EQ(deps_of({shape_module(),
                       extra_module(),
                       {.path = "main",
                        .text = "import shape\n"
                                "fn main() { let n = shape.make().area() }\n"}}),
              "main -> shape, zextra\nshape\nzextra -> shape\n");
}

TEST(BoundaryImplEdges, AnUnusedImplAddsNothing) {
    EXPECT_EQ(deps_of({shape_module(),
                       extra_module(),
                       {.path = "main",
                        .text = "import shape\n"
                                "fn main() { let n = shape.make().w }\n"}}),
              "main -> shape\nshape\nzextra -> shape\n");
}

TEST(BoundaryImplEdges, AConstraintMetByAnImplAddsTheProvider) {
    EXPECT_EQ(deps_of({shape_module(),
                       extra_module(),
                       {.path = "area",
                        .text = "import zextra.{Area}\n"
                                "pub fn total<T: Area>(t: T) -> u32 { return t.area() }\n"},
                       {.path = "main",
                        .text = "import shape\n"
                                "import area\n"
                                "fn main() { let n = area.total(shape.make()) }\n"}}),
              "area -> zextra\nmain -> area, shape, zextra\nshape\nzextra -> shape\n");
}

// ----- The checked interface -----

[[nodiscard]] std::vector<std::string> interfaces_of(std::vector<Module> modules) {
    const Typed typed = type_check(std::move(modules), {.keep_interface = true});
    EXPECT_TRUE(typed.analysis.diagnostics.empty());
    return typed.analysis.checked_interface;
}

// The checked interface of the first module.
[[nodiscard]] std::string interface_of(std::string text) {
    const std::vector<std::string> found =
        interfaces_of({{.path = "main", .text = std::move(text)}});
    return found.empty() ? std::string{} : found.front();
}

struct Edit {
    std::string_view what;
    std::string_view before;
    std::string_view after;
};

TEST(BoundaryCheckedInterface, AnEditThatACallerCanDependOnChangesIt) {
    const std::array edits{
        Edit{.what = "static origin",
             .before = "pub interface I { static fn g() -> str }\n",
             .after = "pub interface I { static fn g() -> str from static }\n"},
        Edit{.what = "static origin of a method",
             .before = "pub struct P { pub static fn g() -> str { return \"p\" } }\n",
             .after = "pub struct P { pub static fn g() -> str from static { return \"p\" } }\n"},
        Edit{.what = "enum method",
             .before = "pub enum E { a }\n",
             .after = "pub enum E { a, pub fn f() {} }\n"},
        Edit{.what = "from case",
             .before = "pub enum A { x }\npub enum E { a(A) }\n",
             .after = "pub enum A { x }\npub enum E { a(from A) }\n"},
        Edit{.what = "second conformance of an enum",
             .before = "pub interface I {}\npub interface J {}\npub enum E: I { a }\n",
             .after = "pub interface I {}\npub interface J {}\npub enum E: I + J { a }\n"},
        Edit{.what = "second conformance of a struct",
             .before = "pub interface I {}\npub interface J {}\npub struct S: I {}\n",
             .after = "pub interface I {}\npub interface J {}\npub struct S: I + J {}\n"},
        Edit{.what = "constant visibility",
             .before = "pub struct S { pub a: u8 = 1 }\npub const k: u8 = 1\n",
             .after = "pub struct S { pub a: u8 = 1 }\nconst k: u8 = 1\n"},
        Edit{.what = "constant value",
             .before = "pub const size: usize = 4\n",
             .after = "pub const size: usize = 8\n"},
        Edit{.what = "constant struct value",
             .before = "pub struct P { pub n: u32 }\npub const p = P { n: 1 }\n",
             .after = "pub struct P { pub n: u32 }\npub const p = P { n: 2 }\n"},
        Edit{.what = "private field default",
             .before = "pub struct S { pub a: u32, b: u32 = 3 }\n",
             .after = "pub struct S { pub a: u32, b: u32 }\n"},
        Edit{.what = "private field type",
             .before = "pub struct S { b: u8 = 0 }\n",
             .after = "pub struct S { b: u64 = 0 }\n"},
        Edit{.what = "private field place",
             .before = "pub struct S { pub a: u8, b: u16 }\n",
             .after = "pub struct S { b: u16, pub a: u8 }\n"},
        Edit{.what = "public field default value",
             .before = "pub struct S { pub a: u32 = 1 }\n",
             .after = "pub struct S { pub a: u32 = 2 }\n"},
        Edit{.what = "borrowable storage",
             .before = "pub struct P { b: [u8; 2] = [1, 2] }\n",
             .after = "pub struct P { b: u8 = 1 }\n"},
        Edit{
            .what = "generic body requirement",
            .before =
                "fn never<T>() -> T { return never() }\npub fn f<T>(take a: T) -> T { return a }\n",
            .after =
                "fn never<T>() -> T { return never() }\npub fn f<T>(take a: T) -> T { return never() }\n"},
        Edit{.what = "parameter mode",
             .before = "pub fn f(a: u32) {}\n",
             .after = "pub fn f(take a: u32) {}\n"},
        Edit{.what = "parameter name",
             .before = "pub fn f(a: u32) {}\n",
             .after = "pub fn f(b: u32) {}\n"},
        Edit{.what = "origin",
             .before = "pub fn f(a: View<u8>, b: View<u8>) -> View<u8> from a { return a }\n",
             .after = "pub fn f(a: View<u8>, b: View<u8>) -> View<u8> from b { return b }\n"},
        Edit{.what = "attribute",
             .before = "pub struct S { pub a: u32 }\n",
             .after = "@repr(C)\npub struct S { pub a: u32 }\n"},
        Edit{.what = "type behind an alias",
             .before = "type A = u8\npub fn f(a: A) {}\n",
             .after = "type A = u16\npub fn f(a: A) {}\n"},
        Edit{
            .what = "impl",
            .before = "pub interface I { fn g() }\npub struct S { n: u32 }\n",
            .after =
                "pub interface I { fn g() }\npub struct S { n: u32 }\nimpl I for S { pub fn g() {} }\n"},
        Edit{.what = "struct visibility",
             .before = "pub struct S { pub a: u32 }\n",
             .after = "struct S { pub a: u32 }\n"},
        Edit{.what = "float value",
             .before = "pub const x: f64 = 1.5\n",
             .after = "pub const x: f64 = 2.5\n"},
        Edit{.what = "private default behind a constant",
             .before = "pub struct S { pub a: u8, b: u8 = 1 }\npub const c = S { a: 0 }\n",
             .after = "pub struct S { pub a: u8, b: u8 = 2 }\npub const c = S { a: 0 }\n"},
        Edit{.what = "drop block",
             .before = "pub struct S { n: u8 }\n",
             .after = "pub struct S { n: u8\n drop { } }\n"},
        Edit{.what = "drop block of a private struct",
             .before = "struct S { n: u8 }\npub type A = S\n",
             .after = "struct S { n: u8\n drop { } }\npub type A = S\n"},
        Edit{.what = "parameter held by value",
             .before = "pub struct W<T> { item: T }\n",
             .after = "pub struct W<T> { n: u8 }\n"},
    };
    for (const Edit& edit : edits) {
        EXPECT_NE(interface_of(std::string{edit.before}), interface_of(std::string{edit.after}))
            << edit.what;
    }
}

TEST(BoundaryCheckedInterface, ANameBoundToAnotherInterfaceChangesIt) {
    const Module one{.path = "a", .text = "pub interface Show { fn show() -> u32 }\n"};
    const Module other{.path = "b", .text = "pub interface Show { fn show() -> u32 }\n"};
    const auto with = [&](std::string_view from) {
        const std::vector<std::string> found = interfaces_of(
            {{.path = "main",
              .text = std::format("import {}.{{Show}}\n"
                                  "pub struct S: Show {{ pub fn show() -> u32 {{ return 0 }} }}\n",
                                  from)},
             one,
             other});
        const auto own = std::ranges::find_if(
            found, [](const std::string& text) { return text.starts_with("module main\n"); });
        return own != found.end() ? *own : std::string{};
    };
    EXPECT_NE(with("a"), with("b"));
}

TEST(BoundaryCheckedInterface, AnEditOfAPrivateBodyKeepsIt) {
    EXPECT_EQ(interface_of("pub fn f() -> u32 { return 1 }\nfn g() {}\n"),
              interface_of("pub fn f() -> u32 { return 2 }\nfn g() { let x: u8 = 0 }\n"));
    EXPECT_EQ(interface_of("pub struct S { n: u8\n drop { } }\n"),
              interface_of("pub struct S { n: u8\n drop { n = 0 } }\n"));
}

TEST(BoundaryCheckedInterface, OneEntryForEachModule) {
    EXPECT_EQ(interfaces_of({shape_module(), extra_module()}).size(), 2U);
}

}  // namespace
