// The types of declarations (slice 5 spec, R8, R14 and E4a): written types, signatures, fields and
// payloads, the containment and alias cycles, and the order and limit of the diagnostics.
#include "analysis/analysis.hpp"
#include "analysis/context.hpp"
#include "analysis/declarations.hpp"
#include "analysis/storage.hpp"
#include "analysis_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ostream>
#include <print>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using analysis_fixture::type_check;
using analysis_fixture::type_errors;
using analysis_fixture::Typed;
using names_fixture::Reported;
using nex::analysis::ParameterSite;
using nex::analysis::TypeKind;
using nex::analysis::TypeRef;
using nex::analysis::detail::Context;
using nex::analysis::detail::declare_types;
using nex::analysis::detail::fn_types;
using nex::analysis::detail::FnTable;
using nex::analysis::detail::FnTypes;
using nex::analysis::detail::make_context;
using nex::analysis::detail::StorageFacts;
using nex::names::SymbolId;
using nex::names::SymbolKind;

// The types of the parameters of the function, in order.
[[nodiscard]] std::vector<TypeRef> parameters(const Typed& typed, nex::FnId fn,
                                              std::uint32_t count) {
    std::vector<TypeRef> types;
    for (std::uint32_t index = 0; index < count; ++index) {
        const std::optional<TypeRef> found =
            typed.analysis.modules.front().bindings.find(ParameterSite{.fn = fn, .index = index});
        if (!found) {
            ADD_FAILURE() << "no binding for parameter " << index;
            continue;
        }
        types.push_back(*found);
    }
    return types;
}

// The signature kept for the function of the first module; an empty one, and a failure, for none.
[[nodiscard]] FnTypes signature_of(const Context& context, std::uint32_t fn) {
    const auto function = context.queries.function({.index = 0}, {.index = fn});
    if (function) {
        if (const auto types = fn_types(context, function->symbol)) {
            return types->get();
        }
    }
    ADD_FAILURE() << "no signature for function " << fn;
    return {};
}

[[nodiscard]] std::vector<std::string> spelled(const Typed& typed,
                                               const std::vector<TypeRef>& types) {
    std::vector<std::string> all;
    all.reserve(types.size());
    for (const TypeRef type : types) {
        all.push_back(typed.analysis.types.spell(type, typed.checked.resolution));
    }
    return all;
}

// The one symbol of the kind and the name that a module declares: built-ins have the names too.
[[nodiscard]] SymbolId symbol_of(const Typed& typed, SymbolKind kind, std::string_view name) {
    std::optional<SymbolId> found;
    for (std::uint32_t index = 0; index < typed.checked.resolution.symbols.size(); ++index) {
        const nex::names::Symbol& symbol = typed.checked.resolution.symbols[index];
        if (symbol.module && symbol.kind == kind && symbol.name == name) {
            EXPECT_FALSE(found.has_value()) << "two symbols named " << name;
            found = SymbolId{.index = index};
        }
    }
    EXPECT_TRUE(found.has_value()) << "no symbol named " << name;
    return found.value_or(SymbolId{});
}

// The type that the function returns, spelled; "none" where there is none.
[[nodiscard]] std::string returned(const Typed& typed, SymbolKind kind, std::string_view name) {
    const auto found = typed.analysis.returned.find(symbol_of(typed, kind, name));
    return found == typed.analysis.returned.end()
               ? std::string{"none"}
               : typed.analysis.types.spell(found->second, typed.checked.resolution);
}

// What the declarations say of the symbol, spelled; "none" where they say nothing.
[[nodiscard]] std::string declared(const Typed& typed, SymbolKind kind, std::string_view name) {
    const std::optional<TypeRef> type =
        typed.analysis.declared.at(symbol_of(typed, kind, name).index);
    return type ? typed.analysis.types.spell(*type, typed.checked.resolution) : std::string{"none"};
}

struct Row {
    std::string_view source;
    std::uint64_t line{};
};

// Each source gives one NX0401, on the line of the row.
void expect_one_nx0401(const std::vector<Row>& rows) {
    for (const Row& row : rows) {
        SCOPED_TRACE(row.source);
        EXPECT_EQ(type_errors(std::string{row.source}),
                  (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = row.line}}));
    }
}

void expect_clean(const std::vector<std::string_view>& sources) {
    for (const std::string_view source : sources) {
        SCOPED_TRACE(source);
        EXPECT_EQ(type_errors(std::string{source}), std::vector<Reported>{});
    }
}

TEST(AnalysisDeclarations, TheFixtureDeclarationsAreClean) {
    EXPECT_EQ(analysis_fixture::codes_in_body(analysis_fixture::kDecls, ""),
              std::vector<std::string>{});
}

TEST(AnalysisDeclarations, ParametersGetTheirTypes) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "type B = View<u8>\n"
                                             "struct Point { x: u8 }\n"
                                             "fn f(a: B, b: Point, c: [u8; 3]) {}\n"}});
    EXPECT_EQ(spelled(typed, parameters(typed, nex::FnId{.index = 0}, 3)),
              (std::vector<std::string>{"View<u8>", "Point", "[u8; 3]"}));
}

TEST(AnalysisDeclarations, TheWrittenTypesAreSpelledAsTheReferenceWritesThem) {
    const Typed typed = type_check(
        {{.path = "main",
          .text = "import std.fs.{File, IoError}\n"
                  "struct Pair<T> { a: T }\n"
                  "fn f<T>(a: T, b: Pair<Buffer<String>>, edit c: ViewMut<f32>,\n"
                  "        d: Result<void, AllocError>, e: Option<[[str; 2]; 3]>, g: File,\n"
                  "        h: IoError, i: isize) {}\n"}});
    EXPECT_EQ(spelled(typed, parameters(typed, nex::FnId{.index = 0}, 8)),
              (std::vector<std::string>{"T", "Pair<Buffer<String>>", "ViewMut<f32>",
                                        "Result<void, AllocError>", "Option<[[str; 2]; 3]>", "File",
                                        "IoError", "isize"}));
}

TEST(AnalysisDeclarations, TheSameTypeIsInternedOnce) {
    const Typed typed =
        type_check({{.path = "main", .text = "fn f(a: View<u8>, b: View<u8>) {}\n"}});
    const std::vector<TypeRef> types = parameters(typed, nex::FnId{.index = 0}, 2);
    ASSERT_EQ(types.size(), 2U);
    EXPECT_EQ(types[0], types[1]);
}

TEST(AnalysisDeclarations, ALiteralLengthInAnyRadix) {
    const Typed typed =
        type_check({{.path = "main", .text = "fn f(a: [u8; 0x10], b: [u8; 0b1_0000]) {}\n"}});
    EXPECT_EQ(spelled(typed, parameters(typed, nex::FnId{.index = 0}, 2)),
              (std::vector<std::string>{"[u8; 16]", "[u8; 16]"}));
}

TEST(AnalysisDeclarations, ALiteralLengthThatDoesNotFitUsizeIsNX0403) {
    EXPECT_EQ(type_errors("fn f(a: [u8; 18446744073709551616]) {}\n"),
              (std::vector<Reported>{{.code = "NX0403", .module = "main", .line = 1}}));
    expect_clean({"fn f(a: [u8; 18446744073709551615]) {}"});
}

TEST(AnalysisDeclarations, AWrongNumberOfTypeArgumentsIsNX0401) {
    expect_one_nx0401({
        {.source = "fn f(a: Result<u8>) {}", .line = 1},
        {.source = "fn f(a: View) {}", .line = 1},
        {.source = "fn f(a: u8<bool>) {}", .line = 1},
        {.source = "fn f(a: Option<u8, u8>) {}", .line = 1},
        {.source = "type B = View", .line = 1},
        {.source = "struct Pair<T> { a: T }\nfn f(a: Pair) {}", .line = 2},
        {.source = "struct Pair<T> { a: T }\nfn f(a: Pair<u8, u8>) {}", .line = 2},
        {.source = "type B = u8\nfn f(a: B<u8>) {}", .line = 2},
        {.source = "fn f<T>(a: T<u8>) {}", .line = 1},
    });
    expect_clean({
        "fn f(a: View<u8>) {}",
        "struct Pair<T> { a: T }\nfn f(a: Pair<u8>) {}",
        "fn f(a: Result<void, AllocError>) {}",
    });
}

TEST(AnalysisDeclarations, EveryDeclaredTypeIsChecked) {
    expect_one_nx0401({
        {.source = "fn f() -> View { return 0 }", .line = 1},
        {.source = "fn f() throws(Option) {}", .line = 1},
        {.source = "struct S { a: View }", .line = 1},
        {.source = "enum F { a(Buffer) }", .line = 1},
        {.source = "struct S {\n    fn get(a: View) {}\n}", .line = 2},
        {.source = "interface I {\n    fn a(x: Result<u8>)\n}", .line = 2},
        {.source = "interface I {\n    fn a() -> View\n}", .line = 2},
        {.source = "interface I { fn a() }\nimpl I for View {\n    fn a() {}\n}", .line = 2},
        {.source = "const c: View = 1", .line = 1},
    });
}

// ADR 0044: the type of a `from` case names one case of its enum, and has no type parameter.
TEST(AnalysisDeclarations, ABadFromCaseIsNX0505) {
    const std::vector<Row> rows{
        {.source = "enum F { x }\nenum E {\n    a(from F),\n    b(from F),\n}", .line = 4},
        {.source = "enum F { x }\ntype G = F\nenum E {\n    a(from F),\n    b(from G),\n}",
         .line = 5},
        {.source = "const kN: usize = 1 + 1\ntype A = [u8; kN]\nenum E {\n    a(from [u8; 2]),\n"
                   "    b(from A),\n}",
         .line = 5},
        {.source = "enum E<T> {\n    a(from T),\n    b,\n}", .line = 2},
        {.source = "enum E<T> {\n    a(from Buffer<T>),\n}", .line = 2},
    };
    for (const Row& row : rows) {
        SCOPED_TRACE(row.source);
        EXPECT_EQ(type_errors(std::string{row.source}),
                  (std::vector<Reported>{{.code = "NX0505", .module = "main", .line = row.line}}));
    }
    expect_clean({
        "enum F { x }\nenum E { a(F), b(from F), c(F) }",
        "enum F { x }\nenum G { x }\nenum E { a(from F), b(from G) }",
        "enum F { x }\nenum E { a(from F) }\nenum H { a(from F) }",
        "enum E<T> { a(from u8), b(T) }",
    });
    // A type that is wrong already says nothing more.
    EXPECT_EQ(type_errors("enum E {\n    a(from Buffer),\n    b(from Buffer),\n}\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 2},
                                     {.code = "NX0401", .module = "main", .line = 3}}));
}

TEST(AnalysisDeclarations, AnInterfaceIsNoValueType) {
    EXPECT_EQ(type_errors("interface I { fn a() }\nfn f(x: I) {}\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 2}}));
    expect_one_nx0401({
        {.source = "interface I { fn a() }\ntype J = I\nfn f(x: J) {}", .line = 2},
        {.source = "interface I { fn a() }\nfn f(x: View<I>) {}", .line = 2},
    });
}

TEST(AnalysisDeclarations, AStructThatContainsItselfIsReportedOnce) {
    EXPECT_EQ(type_errors("struct A { b: B }\nstruct B { a: A }\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 1}}));
    expect_one_nx0401({
        {.source = "struct C { x: Option<C> }", .line = 1},
        {.source = "struct A { xs: [A; 2] }", .line = 1},
        {.source = "struct A { n: u8, r: Result<u8, A> }", .line = 1},
        {.source = "struct A {\n    n: u8,\n    a: A,\n}", .line = 3},
        {.source = "enum L {\n    nil,\n    cons(u8, L),\n}", .line = 3},
        {.source = "struct A { b: B }\nenum B { some(A) }", .line = 1},
        {.source = "type R = [S; 1]\nstruct S { x: R }", .line = 2},
        {.source = "struct A<T> { x: Option<A<T>> }", .line = 1},
        {.source = "struct B { u: u8 }\nstruct A { b: B, c: C }\nstruct C { a: A }", .line = 2},
        {.source = "struct A { a: A, b: B }\nstruct B { a: A }", .line = 1},
        // Through a generic struct or enum that holds its parameter by value.
        {.source = "struct Box<T> { v: T }\nstruct A { b: Box<A> }", .line = 2},
        {.source = "enum M<T> { some(T) }\nstruct A { m: M<A> }", .line = 2},
        {.source = "struct W<T> { v: Box<T> }\nstruct Box<T> { v: [T; 1] }\nstruct A { w: W<A> }",
         .line = 3},
        {.source = "struct Second<T, U> { u: U }\nstruct A { p: Second<u8, A> }", .line = 2},
    });
    expect_clean({
        "struct D { xs: Buffer<D> }",
        "struct Pair<T> { a: u8 }\nstruct A { p: Pair<A> }",
        "struct Box<T> { v: T }\nstruct A { b: Box<Buffer<A>> }",
        "struct Second<T, U> { u: U }\nstruct A { p: Second<A, u8> }",
        "struct Ref<T> { v: Buffer<T> }\nstruct Box<T> { v: T }\nstruct A { b: Box<Ref<A>> }",
    });
    // Nor does one hold itself through a view, which no field holds (ADR 0022).
    for (const std::string_view source :
         {"struct G { xs: View<G> }\n", "struct H { xs: ViewMut<H> }\n"}) {
        EXPECT_EQ(type_errors(std::string{source}),
                  (std::vector<Reported>{{.code = "NX0208", .module = "main", .line = 1}}))
            << source;
    }
}

// A cycle is reported at its own first declaration: neither what leads to it nor what it leads to
// is named, unless that is a cycle too.
TEST(AnalysisDeclarations, EachCycleOfContainmentIsReportedAtItsFirstDeclaration) {
    EXPECT_EQ(type_errors("struct Before { b: B }\n"
                          "struct A { x: u8, b: Option<B> }\n"
                          "struct B { d: D, a: [A; 2] }\n"
                          "struct After { x: u8 }\n"
                          "struct D { n: After, d: D }\n"
                          "struct Twice { b: B, c: B, d: D }\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 2},
                                     {.code = "NX0401", .module = "main", .line = 5}}));
}

// More type arguments than one node of a list has.
TEST(AnalysisDeclarations, ALongListOfTypeArgumentsHoldsWhatItsParametersAre) {
    std::string parameters;
    std::string scalars;
    for (int k = 0; k < 40; ++k) {
        parameters += std::format("T{}, ", k);
        scalars += "u8, ";
    }
    const std::string wide = std::format("struct Wide<{}L> {{ v: L }}\n", parameters);
    EXPECT_EQ(type_errors(wide + std::format("struct A {{ w: Wide<{}A> }}\n", scalars)),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 2}}));
    EXPECT_EQ(type_errors(wide + std::format("struct A {{ w: Wide<A, {}> }}\n",
                                             scalars.substr(0, scalars.size() - 2))),
              std::vector<Reported>{});
}

TEST(AnalysisDeclarations, AnAliasCycleIsReportedOnce) {
    EXPECT_EQ(type_errors("type A = B\ntype B = [A; 1]\n"),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 1}}));
    expect_one_nx0401({
        {.source = "type A = A", .line = 1},
        {.source = "type A = View<A>", .line = 1},
        {.source = "type C = D\ntype D = C\nfn f(x: C) {}", .line = 1},
        {.source = "type E = F\ntype F = Option<F>\nstruct S { e: E }", .line = 2},
    });
}

TEST(AnalysisDeclarations, ARejectedSignatureStopsBodies) {
    const Typed typed = type_check(
        {{.path = "main", .text = "struct C { x: Option<C> }\nfn f() {\n    let x = 5\n}\n"}});
    EXPECT_TRUE(typed.analysis.signatures_rejected);
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 1}}));
}

TEST(AnalysisDeclarations, OnlyASignaturePlaceRejectsTheSignatures) {
    const Typed typed = type_check({{.path = "main", .text = "const c: View = 1\n"}});
    EXPECT_FALSE(typed.analysis.signatures_rejected);
    EXPECT_EQ(typed.analysis.diagnostics.size(), 1U);
}

TEST(AnalysisDeclarations, DiagnosticsAreInModuleOrder) {
    const Typed typed = type_check({{.path = "b", .text = "fn f(a: View) {}\n"},
                                    {.path = "a", .text = "\nfn f(a: Option) {}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0401", .module = "a", .line = 2},
                                     {.code = "NX0401", .module = "b", .line = 1}}));
}

TEST(AnalysisDeclarations, AnIdOfAnotherModuleIsNotTheIdThatAFunctionTakes) {
    const Typed typed =
        type_check({{.path = "users",
                     .text = "pub struct UserId { pub value: u64 }\n"
                             "pub fn find(id: UserId) -> u64 { return id.value }\n"},
                    {.path = "orders", .text = "pub struct OrderId { pub value: u64 }\n"},
                    {.path = "main",
                     .text = "import users.{UserId, find}\n"
                             "import orders.{OrderId}\n"
                             "fn lookup() -> u64 {\n"
                             "    _ = find(UserId { value: 1 })\n"
                             "    return find(OrderId { value: 7 })\n"
                             "}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 5}}));
}

TEST(AnalysisDeclarations, ALiteralPastU8IsNX0403WhereverAU8IsExpected) {
    for (const std::string_view statement :
         {"let x: u8 = 300", "take(300)", "let x = S { a: 300 }", "return 300"}) {
        SCOPED_TRACE(statement);
        EXPECT_EQ(type_errors(std::format("struct S {{ a: u8 }}\n"
                                          "fn take(a: u8) {{}}\n"
                                          "fn f() -> u8 {{\n"
                                          "    {}\n"
                                          "    return 255\n"
                                          "}}\n",
                                          statement)),
                  (std::vector<Reported>{{.code = "NX0403", .module = "main", .line = 4}}));
    }
}

TEST(AnalysisDeclarations, ReturnedAndDeclaredTypesAreKept) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "enum E { bad }\n"
                                             "fn g() -> u8 throws(E) { return 0 }\n"
                                             "fn h() -> u8 { return 0 }\n"
                                             "fn v() { let y = false }\n"
                                             "struct S { x: u8 = 1, fn get() -> u8 => x }\n"
                                             "const k = true\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});

    EXPECT_EQ(returned(typed, SymbolKind::function, "g"), "Result<u8, E>");
    EXPECT_EQ(returned(typed, SymbolKind::function, "h"), "u8");
    EXPECT_EQ(returned(typed, SymbolKind::function, "v"), "void");
    EXPECT_EQ(returned(typed, SymbolKind::method, "get"), "u8");
    EXPECT_EQ(typed.analysis.returned.size(), 4U);

    ASSERT_EQ(typed.analysis.declared.size(), typed.checked.resolution.symbols.size());
    EXPECT_EQ(declared(typed, SymbolKind::field, "x"), "u8");
    EXPECT_EQ(declared(typed, SymbolKind::self_value, "self"), "S");
    EXPECT_EQ(declared(typed, SymbolKind::struct_type, "S"), "S");
    EXPECT_EQ(declared(typed, SymbolKind::function, "g"), "none");
    // Neither is annotated: the type is that of the value.
    EXPECT_EQ(declared(typed, SymbolKind::local, "y"), "bool");
    EXPECT_EQ(declared(typed, SymbolKind::constant, "k"), "bool");
}

// The signatures are declared again once their lengths are evaluated.
TEST(AnalysisDeclarations, AReturnedTypeHasItsEvaluatedLength) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "const n: usize = 1 + 1\n"
                                             "fn f() -> [u8; n] { return [0, 0] }\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              std::vector<Reported>{});
    EXPECT_EQ(returned(typed, SymbolKind::function, "f"), "[u8; 2]");
}

// The names, sorted, of the structs and enums in one of the sets of the declarations.
[[nodiscard]] std::vector<std::string_view> named_in(const names_fixture::Checked& checked,
                                                     const std::set<SymbolId>& symbols) {
    std::vector<std::string_view> names;
    names.reserve(symbols.size());
    for (const SymbolId symbol : symbols) {
        names.push_back(nex::names::symbol(checked.resolution, symbol).name);
    }
    std::ranges::sort(names);
    return names;
}

TEST(AnalysisDeclarations, TheHoldersOfBorrowableStorage) {
    const names_fixture::Checked checked = names_fixture::check_one(
        "import std.fs.{File}\n"
        // Each kind of borrowable storage in a field or a payload.
        "struct OfView { v: View<u8> }\n"
        "struct OfViewMut { v: ViewMut<u8> }\n"
        "struct OfStr { v: str }\n"
        "struct OfArray { v: [u8; 2] }\n"
        "struct OfBuffer { v: Buffer<u8> }\n"
        "struct OfString { v: String }\n"
        "enum OfPayload { none, some(u8, Buffer<u8>) }\n"
        // Through Option, Result, another struct or enum, and a type argument that is held.
        "struct OfOption { v: Option<View<u8>> }\n"
        "struct OfResult { v: Result<u8, String> }\n"
        "struct OfStruct { n: u8, v: OfView }\n"
        "struct OfEnum { v: OfPayload }\n"
        "struct Box<T> { v: T }\n"
        "struct OfArgument { v: Box<Buffer<u8>> }\n"
        "struct OfArguments { v: Box<Box<Option<OfStr>>> }\n"
        // None of these: scalars, a File, a bare T, and an argument that is not held.
        "struct OfScalars { a: u8, b: bool, c: f32 }\n"
        "struct OfFile { v: File }\n"
        "enum Flat { a, b }\n"
        "struct Maybe<T> { v: Option<T> }\n"
        "struct OfScalarArgument { v: Box<Maybe<u8>> }\n"
        "struct Tag<T> { n: u8 }\n"
        "struct OfPhantom { v: Tag<Buffer<u8>> }\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);

    EXPECT_EQ(named_in(checked, context.result.storage.borrowable),
              (std::vector<std::string_view>{"OfArgument", "OfArguments", "OfArray", "OfBuffer",
                                             "OfEnum", "OfOption", "OfPayload", "OfResult", "OfStr",
                                             "OfString", "OfStruct", "OfView", "OfViewMut"}));
}

// A Buffer holds a view that is its element, though not by value, and a type argument counts only
// where the struct or enum holds its parameter by value.
TEST(AnalysisDeclarations, TheHoldersOfViewsAndTheParametersHeldByValue) {
    const names_fixture::Checked checked =
        names_fixture::check_one("struct Direct { v: str }\n"
                                 "struct Through { d: Option<Direct> }\n"
                                 "struct InBuffer { v: Buffer<Direct> }\n"
                                 "struct Box<T> { v: T }\n"
                                 "struct Tag<T> { n: u8 }\n"
                                 "struct Row<T> { v: Buffer<T> }\n"
                                 "struct Second<A, B> { t: Tag<A>, r: Row<A>, b: [Box<B>; 2] }\n"
                                 "enum Either<A, B> { none, some(B), both(Second<B, A>) }\n"
                                 "struct Held { v: Box<Direct> }\n"
                                 "struct NotHeld { v: Tag<Direct>, w: Second<Direct, u8> }\n"
                                 "struct Bytes { v: Buffer<u8> }\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);
    EXPECT_EQ(named_in(checked, context.declared.view_holders),
              (std::vector<std::string_view>{"Direct", "Held", "InBuffer", "Through"}));

    std::vector<std::string> held;
    held.reserve(context.result.storage.parameters.size());
    for (const auto& [symbol, index] : context.result.storage.parameters) {
        held.push_back(
            std::format("{} {}", nex::names::symbol(checked.resolution, symbol).name, index));
    }
    std::ranges::sort(held);
    EXPECT_EQ(held, (std::vector<std::string>{"Box 0", "Either 0", "Either 1", "Second 1"}));
}

// The positions of the types that hold in the sense asked.
[[nodiscard]] std::vector<std::size_t> positions(const std::vector<TypeRef>& types,
                                                 const auto& holds) {
    std::vector<std::size_t> found;
    for (std::size_t at = 0; at < types.size(); ++at) {
        if (holds(types[at])) {
            found.push_back(at);
        }
    }
    return found;
}

TEST(AnalysisDeclarations, WhatATypeHoldsThatCanBeBorrowed) {
    const names_fixture::Checked checked = names_fixture::check_one(
        "import std.fs.{File}\n"
        "struct Owner { v: Buffer<u8> }\n"
        "struct Box<T> { v: Option<T> }\n"
        "struct Tag<T> { n: u8 }\n"
        "struct Row<T> { v: Buffer<T> }\n"
        "struct Second<A, B> { t: Tag<A>, b: Box<B> }\n"
        "enum Either<T> { none, some(u8, T) }\n"
        "type Bytes = Option<Buffer<u8>>\n"
        "fn f<T, U>(a0: u8, a1: File, a2: T, a3: View<T>, a4: str, a5: [T; 2], a6: Buffer<T>,\n"
        "    a7: String, a8: Owner, a9: Option<T>, a10: Option<Owner>, a11: Bytes,\n"
        "    a12: Result<u8, Buffer<u8>>, a13: Result<Buffer<u8>, u8>, a14: Result<u8, T>,\n"
        "    a15: Box<T>, a16: Box<u8>, a17: Box<Buffer<u8>>, a18: Tag<T>, a19: Tag<Buffer<u8>>,\n"
        "    a20: Row<T>, a21: Second<Buffer<T>, u8>, a22: Second<u8, Box<T>>, a23: Either<T>,\n"
        "    a24: Either<[u8; 2]>, a25: Box<Owner>) {}\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);
    ASSERT_TRUE(context.reports.empty());

    StorageFacts facts{context.result};
    const std::vector<TypeRef> types = signature_of(context, 0).params;
    ASSERT_EQ(types.size(), 26U);
    const auto storage =
        positions(types, [&facts](const TypeRef& type) { return facts.holds_storage(type); });
    const auto parameter =
        positions(types, [&facts](const TypeRef& type) { return facts.holds_parameter(type); });
    const auto visible =
        positions(types, [&facts](const TypeRef& type) { return facts.visibly_holds(type); });
    EXPECT_EQ(storage,
              (std::vector<std::size_t>{3, 4, 5, 6, 7, 8, 10, 11, 12, 13, 17, 20, 24, 25}));
    EXPECT_EQ(parameter, (std::vector<std::size_t>{2, 5, 9, 14, 15, 22, 23}));
    EXPECT_EQ(visible, (std::vector<std::size_t>{3, 4, 5, 6, 7, 11, 13}));
}

// Each alias names the one before it twice, so the type has 2^60 parts and 61 that differ.
TEST(AnalysisDeclarations, ATypeThatSharesItsPartsIsAskedOnce) {
    std::string text{"type A0 = Buffer<u8>\n"};
    for (int level = 1; level <= 60; ++level) {
        text += std::format("type A{0} = Result<A{1}, A{1}>\n", level, level - 1);
    }
    const names_fixture::Checked checked = names_fixture::check_one(text + "fn f(a: A60) {}\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);
    StorageFacts facts{context.result};
    const std::vector<TypeRef> types = signature_of(context, 0).params;
    ASSERT_EQ(types.size(), 1U);
    const TypeRef type = types.front();
    EXPECT_TRUE(facts.holds_storage(type));
    EXPECT_TRUE(facts.visibly_holds(type));
    EXPECT_FALSE(facts.holds_parameter(type));
}

// A context that no walker has registered with evaluates no length: the array is an error, nothing
// is reported and the rest is typed.
TEST(AnalysisDeclarations, WithoutAWalkerAComputedLengthIsAnError) {
    const names_fixture::Checked checked =
        names_fixture::check_one("fn f(a: [u8; 1 + 2], b: [u8; 3], c: u16) {}\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);
    std::vector<TypeKind> kinds;
    for (const TypeRef type : signature_of(context, 0).params) {
        kinds.push_back(context.result.types.get(type).kind);
    }
    EXPECT_EQ(kinds, (std::vector{TypeKind::error, TypeKind::array, TypeKind::u16}));
    EXPECT_TRUE(context.reports.empty());
}

// ----- The table of signatures -----

[[nodiscard]] FnTypes giving(std::uint32_t type) {
    return FnTypes{.params = {TypeRef{.index = type}},
                   .modes = {},
                   .result = {.index = type},
                   .throws = std::nullopt};
}

TEST(FnTable, ASignatureIsFoundOnceItIsSet) {
    FnTable table{{{.index = 2}, {.index = 5}, {.index = 9}}};
    // In another order than that of the symbols, as the methods of impls come.
    table.set({.index = 9}, giving(90));
    table.set({.index = 2}, giving(20));
    const auto last = table.find({.index = 9});
    ASSERT_TRUE(last.has_value());
    EXPECT_EQ(last->get().result, TypeRef{.index = 90});
    const auto first = table.find({.index = 2});
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->get().result, TypeRef{.index = 20});
}

TEST(FnTable, NothingIsFoundForASymbolWithoutASignature) {
    FnTable table{{{.index = 2}, {.index = 5}}};
    table.set({.index = 2}, giving(20));
    // One that is not set yet, and symbols that are not functions.
    for (const std::uint32_t symbol : {0U, 5U, 7U, 100U}) {
        EXPECT_FALSE(table.find({.index = symbol}).has_value()) << symbol;
    }
    EXPECT_FALSE(FnTable{}.find({.index = 0}).has_value());
}

// Calls hold spans of the parameters while other functions are declared.
TEST(FnTable, ASignatureStaysWhereItIsWhileOthersAreSet) {
    constexpr std::uint32_t kCount = 1000;
    std::vector<SymbolId> symbols;
    symbols.reserve(kCount);
    for (std::uint32_t at = 0; at < kCount; ++at) {
        symbols.push_back({.index = 3 * at});
    }
    FnTable table{std::move(symbols)};
    table.set({.index = 1500}, giving(7));
    const auto held = table.find({.index = 1500});
    ASSERT_TRUE(held.has_value());
    const std::span<const TypeRef> params = held->get().params;
    for (std::uint32_t at = 0; at < kCount; ++at) {
        if (at != 500) {
            table.set({.index = 3 * at}, giving(at));
        }
    }
    const auto again = table.find({.index = 1500});
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(&held->get(), &again->get());
    EXPECT_EQ(params.data(), again->get().params.data());
    EXPECT_EQ(params.front(), TypeRef{.index = 7});
}

TEST(FnTable, ASymbolThatIsNotAFunctionCannotBeSet) {
    FnTable table{{{.index = 2}, {.index = 5}}};
    EXPECT_THROW(table.set({.index = 3}, giving(1)), std::out_of_range);
    EXPECT_THROW(table.set({.index = 6}, giving(1)), std::out_of_range);
    EXPECT_FALSE(table.find({.index = 5}).has_value());
}

// The methods of an impl get their symbols after those of all functions, so here the order of
// declaration is not that of the symbols.
TEST(AnalysisDeclarations, FunctionsAndMethodsInAnyOrderHaveTheirSignatures) {
    const names_fixture::Checked checked =
        names_fixture::check_one("interface I { fn m() -> u8 }\n"
                                 "interface J { fn n() -> u16 }\n"
                                 "struct S {\n    x: u8\n    fn own() -> u32 { return 1 }\n}\n"
                                 "impl I for S { fn m() -> u8 { return 1 } }\n"
                                 "fn f() -> u64 { return 1 }\n"
                                 "impl J for S { fn n() -> u16 { return 1 } }\n"
                                 "fn g() -> i8 { return 1 }\n");
    ASSERT_EQ(names_fixture::reported(checked), std::vector<Reported>{});
    Context context = make_context(checked.map, checked.package, checked.resolution, {});
    declare_types(context);
    std::set<TypeKind> results;
    for (std::uint32_t fn = 0; fn < checked.package.modules.front().tree.fn_count(); ++fn) {
        results.insert(context.result.types.get(signature_of(context, fn).result).kind);
    }
    EXPECT_EQ(results,
              (std::set{TypeKind::u8, TypeKind::u16, TypeKind::u32, TypeKind::u64, TypeKind::i8}));
}

// ----- What the refactor of slice 5 must keep: bindings, shared types and type numbers -----

// The bindings of the module "main" in the order of their sites: the kind of the site (0 statement,
// 1 pattern, 2 catch, 3 parameter), and the number and the spelling of the type.
struct Bound {
    std::size_t site{};
    std::uint32_t type{};
    std::string spelled;

    friend bool operator==(const Bound&, const Bound&) = default;

    friend std::ostream& operator<<(std::ostream& out, const Bound& bound) {
        std::print(out, "{{{}, {}, {}}}", bound.site, bound.type, bound.spelled);
        return out;
    }
};

[[nodiscard]] std::vector<Bound> bindings_of(const Typed& typed) {
    std::vector<Bound> all;
    for (const auto& [site, type] : typed.analysis.modules.front().bindings.entries()) {
        all.push_back({.site = site.index(),
                       .type = type.index,
                       .spelled = typed.analysis.types.spell(type, typed.checked.resolution)});
    }
    return all;
}

[[nodiscard]] std::vector<std::string> types_of(const Typed& typed) {
    std::vector<std::string> all;
    all.reserve(typed.analysis.types.size());
    for (std::uint32_t at = 0; at < typed.analysis.types.size(); ++at) {
        all.push_back(typed.analysis.types.spell(TypeRef{.index = at}, typed.checked.resolution));
    }
    return all;
}

TEST(AnalysisDeclarations, ABindingAtEachKindOfSite) {
    const Typed typed =
        type_check({{.path = "main",
                     .text = "enum E { bad(u8) }\n"
                             "fn g() -> u8 throws(E) { return 0 }\n"
                             "fn f(c: bool) {\n"
                             "    let x = g() catch |e| {\n"
                             "        return\n"
                             "    }\n"
                             "    for i in 0..2 {}\n"
                             "    match Option.some(x) { .some(v) => {}, .none => {} }\n"
                             "}\n"}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    EXPECT_EQ(bindings_of(typed), (std::vector<Bound>{{.site = 0, .type = 5, .spelled = "u8"},
                                                      {.site = 0, .type = 1, .spelled = "usize"},
                                                      {.site = 1, .type = 5, .spelled = "u8"},
                                                      {.site = 2, .type = 3, .spelled = "E"},
                                                      {.site = 3, .type = 2, .spelled = "bool"}}));
}

TEST(AnalysisDeclarations, ATypeNamedBeforeAndAfterItsDeclarationIsOneType) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn early(a: S, b: A) {}\n"
                                             "struct S { x: u8 }\n"
                                             "type A = [S; 2]\n"
                                             "fn late(a: S, b: A) {}\n"}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    const Bound s{.site = 3, .type = 4, .spelled = "S"};
    const Bound a{.site = 3, .type = 5, .spelled = "[S; 2]"};
    EXPECT_EQ(bindings_of(typed), (std::vector<Bound>{s, a, s, a}));
}

TEST(AnalysisDeclarations, AnErroneousAliasUsedTwiceIsReportedOnce) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "type B = View\n"
                                             "fn f(a: B) {}\n"
                                             "fn g(a: B) {}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 1}}));
    const Bound error{.site = 3, .type = 3, .spelled = "<error>"};
    EXPECT_EQ(bindings_of(typed), (std::vector<Bound>{error, error}));
    EXPECT_TRUE(typed.analysis.signatures_rejected);
}

TEST(AnalysisDeclarations, AnErrorWrittenTwiceIsReportedTwice) {
    const Typed typed = type_check({{.path = "main", .text = "fn f(a: View, b: View) {}\n"}});
    const Reported report{.code = "NX0401", .module = "main", .line = 1};
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{report, report}));
    const Bound error{.site = 3, .type = 4, .spelled = "<error>"};
    EXPECT_EQ(bindings_of(typed), (std::vector<Bound>{error, error}));
}

// The length is typed while the written type of the parameter is, and the annotated let in it types
// a written type of its own.
TEST(AnalysisDeclarations, AMatchInALengthTypesItsAnnotatedLet) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "enum E { a, b }\n"
                                             "const C: E = .a\n"
                                             "fn f(x: [u8; match C { .a => 2, .b => {\n"
                                             "    let k: u16 = 1\n"
                                             "} }]) {}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 3}}));
    EXPECT_EQ(types_of(typed), (std::vector<std::string>{"<handed off>", "usize", "bool", "E",
                                                         "void", "<error>", "u8", "u16"}));
    EXPECT_EQ(bindings_of(typed),
              (std::vector<Bound>{{.site = 0, .type = 7, .spelled = "u16"},
                                  {.site = 3, .type = 5, .spelled = "<error>"}}));
}

TEST(AnalysisDeclarations, ACatchOfACallInALengthTypesItsAnnotatedLet) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "enum E { a }\n"
                                             "fn g() -> usize throws(E) { return 1 }\n"
                                             "fn f(x: [u8; g() catch {\n"
                                             "    let k: u16 = 1\n"
                                             "}]) {}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 3}}));
    EXPECT_EQ(
        types_of(typed),
        (std::vector<std::string>{"<handed off>", "usize", "bool", "E", "void", "<error>",
                                  "Result<usize, E>", "u8", "Result<usize, <handed off>>", "u16"}));
    EXPECT_EQ(bindings_of(typed),
              (std::vector<Bound>{{.site = 0, .type = 9, .spelled = "u16"},
                                  {.site = 3, .type = 5, .spelled = "<error>"}}));
}

TEST(AnalysisDeclarations, ACatchOfAConstantInALengthTypesItsAnnotatedLet) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "const R: Result<usize, bool> = .ok(1)\n"
                                             "fn f(x: [u8; R catch {\n"
                                             "    let k: u16 = 1\n"
                                             "}], y: u16) {}\n"}});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 2}}));
    EXPECT_EQ(types_of(typed),
              (std::vector<std::string>{"<handed off>", "usize", "bool", "void", "<error>", "u16",
                                        "Result<usize, bool>", "u8"}));
    EXPECT_EQ(bindings_of(typed), (std::vector<Bound>{{.site = 0, .type = 5, .spelled = "u16"},
                                                      {.site = 3, .type = 4, .spelled = "<error>"},
                                                      {.site = 3, .type = 5, .spelled = "u16"}}));
}

TEST(AnalysisDeclarations, ALengthThatIsAConstantExpressionGivesTheParameterItsType) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "const N: usize = 2\n"
                                             "fn f(a: [u8; N + 1]) {}\n"}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    EXPECT_EQ(bindings_of(typed),
              (std::vector<Bound>{{.site = 3, .type = 6, .spelled = "[u8; 3]"}}));
    EXPECT_EQ(types_of(typed), (std::vector<std::string>{"<handed off>", "usize", "bool", "void",
                                                         "<error>", "u8", "[u8; 3]"}));
    EXPECT_EQ(declared(typed, SymbolKind::constant, "N"), "usize");
}

// An alias whose length is evaluated has no parts where it is named, and waits for that length.
TEST(AnalysisDeclarations, ANameOfAnAliasThatWaitsForItsLengthIsTypedWithIt) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "const N: usize = 1 + 1\n"
                                             "type Row = [u8; N + 1]\n"
                                             "fn f(a: Row, b: Option<Row>) -> Row { return a }\n"
                                             "struct S { r: Row }\n"}});
    EXPECT_EQ(typed.analysis.diagnostics.size(), 0U);
    EXPECT_EQ(spelled(typed, parameters(typed, nex::FnId{.index = 0}, 2)),
              (std::vector<std::string>{"[u8; 3]", "Option<[u8; 3]>"}));
    EXPECT_EQ(returned(typed, SymbolKind::function, "f"), "[u8; 3]");
    EXPECT_EQ(declared(typed, SymbolKind::field, "r"), "[u8; 3]");
}

TEST(AnalysisLimit, KeepsTheFirstAndSaysHowManyAreLeft) {
    const Typed typed = type_check({{.path = "main",
                                     .text = "fn f(\n"
                                             "    a: View,\n"
                                             "    b: View,\n"
                                             "    c: View,\n"
                                             "    d: View,\n"
                                             "    e: View,\n"
                                             ") {}\n"}},
                                   {.max_diagnostics = 3});
    EXPECT_EQ(names_fixture::reported_of(typed.checked, typed.analysis.diagnostics),
              (std::vector<Reported>{{.code = "NX0401", .module = "main", .line = 2},
                                     {.code = "NX0401", .module = "main", .line = 3},
                                     {.code = "NX0401", .module = "main", .line = 4},
                                     {.code = "NX0105", .module = "main", .line = 5}}));
    ASSERT_EQ(typed.analysis.diagnostics.size(), 4U);
    EXPECT_EQ(typed.analysis.diagnostics.back().severity, nex::Severity::note);
    EXPECT_EQ(typed.analysis.diagnostics.back().message, "2 further errors were not reported");
    EXPECT_TRUE(typed.analysis.signatures_rejected);
}

}  // namespace
