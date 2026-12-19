// Signatures, types, impls and attributes (slice 4 spec, Check stages 5 and 6): the names in
// headers, fields, payloads and impl heads, the methods that an impl adds to its type, and the gate
// that stops at a rejected signature.
#include "frontend/syntax.hpp"
#include "names/collect.hpp"
#include "names/context.hpp"
#include "names/imports.hpp"
#include "names/name_codes.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "names/signatures.hpp"
#include "names/types.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <span>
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
using names_fixture::deferred_reason;
using names_fixture::Reported;
using names_fixture::reported;
using names_fixture::resolved;
using names_fixture::use_of;
using nex::names::DeferReason;
using nex::names::ModuleId;
using nex::names::Symbol;
using nex::names::SymbolId;
using nex::names::SymbolKind;
using nex::names::UseKind;
using Diagnostics = std::vector<Reported>;

// An interface and a struct with one method each of the name "f".
constexpr std::string_view kInterfaceAndStruct{"interface I {\n"
                                               "    fn f() -> u8\n"
                                               "}\n"
                                               "struct S {\n"
                                               "    fn f() -> u8 {\n"
                                               "        return 1\n"
                                               "    }\n"
                                               "}\n"};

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

// The lines of the related locations of the only diagnostic, with their modules.
[[nodiscard]] std::vector<std::pair<std::string, std::uint64_t>> related(const Checked& checked) {
    std::vector<std::pair<std::string, std::uint64_t>> all;
    if (checked.resolution.diagnostics.size() != 1) {
        ADD_FAILURE() << "expected one diagnostic";
        return all;
    }
    for (const nex::RelatedLocation& location : checked.resolution.diagnostics.front().related) {
        std::string module;
        for (const nex::names::ParsedModule& parsed : checked.package.modules) {
            if (parsed.tree.file() == location.span.file) {
                module = parsed.path;
            }
        }
        const auto at = checked.map.locate(location.span.file, location.span.begin);
        all.emplace_back(std::move(module), at.value_or(nex::LineColumn{}).line);
    }
    return all;
}

using Related = std::vector<std::pair<std::string, std::uint64_t>>;

// The diagnostics of the text and whether it was rejected at a signature.
[[nodiscard]] std::pair<Diagnostics, bool> checked_signature(std::string text) {
    const Checked checked = check_one(std::move(text));
    return {reported(checked), checked.resolution.signatures_rejected};
}

[[nodiscard]] std::pair<Diagnostics, bool> rejected(std::uint64_t line) {
    return {{unresolved("main", line)}, true};
}

[[nodiscard]] std::pair<Diagnostics, bool> accepted_with(std::uint64_t line) {
    return {{unresolved("main", line)}, false};
}

// The context of the package after stage 5.
[[nodiscard]] detail::Context through_signatures(const Checked& checked) {
    detail::Context context = detail::make_context(checked.map, checked.package);
    detail::collect_declarations(context);
    detail::resolve_imports(context);
    detail::resolve_signatures(context);
    return context;
}

// The declaration of that name in the first module.
[[nodiscard]] SymbolId declared_in_main(const detail::Context& context, std::string_view name) {
    const std::optional<SymbolId> found = detail::module_binding(context, ModuleId{}, name);
    if (!found) {
        ADD_FAILURE() << "no declaration " << name;
    }
    return found.value_or(SymbolId{});
}

[[nodiscard]] std::string name_of(const detail::Context& context, std::optional<SymbolId> id) {
    return id ? nex::names::symbol(context.result, *id).name : std::string{"-"};
}

// A function as "<name>(<parameters>)<generics> type=<self type> self=<self symbol>".
[[nodiscard]] std::string
described(const detail::Context& context,
          std::optional<std::reference_wrapper<const detail::FnInfo>> function) {
    if (!function) {
        return "none";
    }
    const detail::FnInfo& info = *function;
    const auto names = [&context](std::span<const SymbolId> ids) {
        std::string all;
        for (const SymbolId id : ids) {
            all += all.empty() ? "" : ", ";
            all += name_of(context, id);
        }
        return all;
    };
    return std::format("{}({})<{}> type={} self={}{}", name_of(context, info.symbol),
                       names(info.params),
                       names(context.tables->generic_scopes.declared(info.types)),
                       name_of(context, info.self_type), name_of(context, info.self_value),
                       info.self_generic ? " generic" : "");
}

}  // namespace

// ----- Signature positions and the gate -----

TEST(NamesSignatures, UnresolvedParameterTypeRejectsTheSignature) {
    EXPECT_EQ(checked_signature("fn f(x: Missing) {\n    undefined_name()\n}\n"), rejected(1));
}

TEST(NamesSignatures, ResultThrowsFieldAndPayloadAreSignaturePositions) {
    EXPECT_EQ(checked_signature("fn f() -> Missing { }\n"), rejected(1));
    EXPECT_EQ(checked_signature("fn f() throws(Missing) { }\n"), rejected(1));
    EXPECT_EQ(checked_signature("struct S {\n    a: Missing,\n}\n"), rejected(2));
    EXPECT_EQ(checked_signature("enum E {\n    c(u8, Missing),\n}\n"), rejected(2));
    EXPECT_EQ(checked_signature("interface I {\n    fn f(x: Missing)\n}\n"), rejected(2));
    EXPECT_EQ(
        checked_signature("struct S {\n    fn f() -> Missing {\n        return 1\n    }\n}\n"),
        rejected(2));
}

TEST(NamesSignatures, TypeArgumentsAndArrayElementsAreResolved) {
    EXPECT_EQ(checked_signature("fn f(x: Option<Missing>) { }\n"), rejected(1));
    EXPECT_EQ(checked_signature("fn f(x: [Missing; 4]) { }\n"), rejected(1));
    EXPECT_EQ(checked_signature("fn f(x: Missing<u8>) { }\n"), rejected(1));
    EXPECT_EQ(checked_signature("fn f(x: Result<[View<u8>; 2], Option<Missing>>) { }\n"),
              rejected(1));
}

TEST(NamesSignatures, ConstraintAliasAndConstAnnotationAreNot) {
    EXPECT_EQ(checked_signature("fn f<T: Missing>() { }\n"), accepted_with(1));
    EXPECT_EQ(checked_signature("type A = Missing\n"), accepted_with(1));
    EXPECT_EQ(checked_signature("const c: Missing = 1\n"), accepted_with(1));
    EXPECT_EQ(checked_signature("struct S: Missing { }\n"), accepted_with(1));
    EXPECT_EQ(checked_signature("enum E: Missing {\n    a,\n}\n"), accepted_with(1));
    EXPECT_EQ(checked_signature("impl Missing for u8 { }\n"), accepted_with(1));
    EXPECT_EQ(checked_signature("interface I { }\nimpl I for Missing { }\n"), accepted_with(2));
}

TEST(NamesSignatures, NameThatIsNotATypeIsNx0301) {
    EXPECT_EQ(checked_signature("fn f(x: print) { }\n"), rejected(1));
    EXPECT_EQ(checked_signature("fn f(x: Copy) { }\n"), rejected(1));
    EXPECT_EQ(checked_signature("fn f(x: f) { }\n"), rejected(1));
    EXPECT_EQ(checked_signature("const c = 1\nfn f(x: c) { }\n"), rejected(2));
    EXPECT_EQ(checked_signature("fn f(x: expect) { }\n"), rejected(1));
}

TEST(NamesSignatures, FailedSegmentStopsThePath) {
    const Checked checked = check_one("struct S { }\nfn f(a: x.y.z, b: S.T) { }\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 2), unresolved("main", 2)}));
    // x, S and T have a use; y and z, after the failed x, have none.
    ASSERT_EQ(checked.resolution.modules.size(), 1U);
    EXPECT_EQ(checked.resolution.modules.front().uses.size(), 3U);
}

TEST(NamesSignatures, PoisonedBindingIsSilent) {
    const Checked checked = check_one("import missing.{T}\n\nfn f(x: T) { }\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 1)}));
    EXPECT_FALSE(checked.resolution.signatures_rejected);
}

// ----- Types from other modules -----

TEST(NamesSignatures, PrivateImportedTypeThroughItsModuleIsNx0302) {
    const Checked checked =
        check({{.path = "header", .text = "pub struct Header { pub length: u8 }\n"},
               {.path = "api",
                .text = "import header.{Header}\n\npub fn parse(input: View<u8>) -> Header {\n"
                        "    return Header { length: input[0] }\n}\n"},
               {.path = "main",
                .text = "import api\n\nfn show(h: api.Header) {\n    print(h.length)\n}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{private_item("main", 3)}));
    EXPECT_EQ(related(checked), (Related{{"api", 1U}}));
    EXPECT_TRUE(checked.resolution.signatures_rejected);
}

TEST(NamesSignatures, PublicTypeImportedFromItsModuleResolves) {
    const Checked checked = check(
        {{.path = "header", .text = "pub struct Header { pub length: u8 }\n"},
         {.path = "main",
          .text = "import header.{Header}\n\nfn show(h: Header) {\n    print(h.length)\n}\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    const Symbol& type = resolved(checked, use_of(checked, "main", "Header", 1));
    EXPECT_EQ(type.kind, SymbolKind::struct_type);
    EXPECT_EQ(type.module, ModuleId{.index = 0});
}

TEST(NamesSignatures, ModuleQualifiedTypeResolves) {
    const Checked checked = check(
        {{.path = "records", .text = "pub enum DecodeError {\n    truncated,\n}\n"},
         {.path = "decode", .text = "import records\n\nfn f() throws(records.DecodeError) { }\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    const Symbol& prefix = resolved(checked, use_of(checked, "decode", "records", 1));
    EXPECT_EQ(prefix.kind, SymbolKind::module);
    const Symbol& type = resolved(checked, use_of(checked, "decode", "DecodeError"));
    EXPECT_EQ(type.kind, SymbolKind::enum_type);
    EXPECT_EQ(type.name, "DecodeError");
}

TEST(NamesSignatures, ReExportedModuleAndStandardTypesResolve) {
    const Checked checked =
        check({{.path = "api", .text = "pub import records\n"},
               {.path = "main",
                .text = "import api\nimport std.fs\n\nfn f(a: api.records.R, b: fs.File) { }\n"},
               {.path = "records", .text = "pub struct R { }\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "R")).kind, SymbolKind::struct_type);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "File")).kind, SymbolKind::builtin_type);
}

TEST(NamesSignatures, AbsentAndPrivateModuleMembersAreReported) {
    const Checked checked =
        check({{.path = "main", .text = "import other\n\nfn f(a: other.Hidden, b: other.No) { }\n"},
               {.path = "other", .text = "struct Hidden { }\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{private_item("main", 3), unresolved("main", 3)}));
}

// ----- Generic parameters and constraints -----

TEST(NamesSignatures, GenericsAndBuiltinConstraintsResolve) {
    const Checked checked =
        check_one("fn min<T: Ordered + Copy>(a: T, b: T) -> T {\n    return a\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "T", 1)).kind, SymbolKind::generic_param);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "Copy")).kind, SymbolKind::constraint);
    EXPECT_EQ(use_of(checked, "main", "Copy").kind, UseKind::constraint);
}

TEST(NamesSignatures, GenericsOfATypeReachItsMembers) {
    const Checked checked = check_one("struct Box<T> {\n    value: T,\n"
                                      "    fn pick<U>(u: U) -> T {\n        return self.value\n"
                                      "    }\n}\nenum E<V> {\n    a(V),\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
}

TEST(NamesSignatures, RepeatedGenericIsNx0303ButNotASignatureError) {
    EXPECT_EQ(checked_signature("fn f<T, T>() { }\n"),
              (std::pair<Diagnostics, bool>{{duplicate("main", 1)}, false}));
}

TEST(NamesSignatures, RepeatedParameterIsASignatureError) {
    EXPECT_EQ(checked_signature("fn f(a: u8, a: u8) { }\n"),
              (std::pair<Diagnostics, bool>{{duplicate("main", 1)}, true}));
}

TEST(NamesSignatures, RepeatedGenericParameterIsNotResolved) {
    EXPECT_EQ(checked_signature("fn f<T, T: Missing>() { }\n"),
              (std::pair<Diagnostics, bool>{{duplicate("main", 1)}, false}));
    EXPECT_EQ(checked_signature("struct S<T, T: Missing> { }\n"),
              (std::pair<Diagnostics, bool>{{duplicate("main", 1)}, false}));
}

TEST(NamesSignatures, RepeatedParameterIsNotResolved) {
    EXPECT_EQ(checked_signature("fn f(a: u8, a: Missing) { }\n"),
              (std::pair<Diagnostics, bool>{{duplicate("main", 1)}, true}));
    // Nor does its array length wait for the bodies.
    const Checked checked = check_one("fn f(a: u8, a: [u8; 4]) { }\n");
    EXPECT_TRUE(detail::pending_lengths(through_signatures(checked)).empty());
}

TEST(NamesSignatures, ConstraintOfTheWrongKindIsDeferred) {
    const Checked checked = check_one("fn f<T: u8>() { }\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "u8"), DeferReason::wrong_kind);
    ASSERT_EQ(checked.resolution.deferred.size(), 1U);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(checked.resolution.deferred.front().node));
}

// ----- Duplicate declarations are not resolved further -----

TEST(NamesSignatures, DuplicateDeclarationsAndMembersAreNotResolved) {
    EXPECT_EQ(checked_signature("struct S { }\nstruct S {\n    a: Missing,\n}\n"),
              (std::pair<Diagnostics, bool>{{duplicate("main", 2)}, false}));
    EXPECT_EQ(checked_signature("fn f() { }\n@bogus\nfn f(x: Missing) { }\n"),
              (std::pair<Diagnostics, bool>{{duplicate("main", 3)}, false}));
    EXPECT_EQ(checked_signature("struct S {\n    a: u8,\n    fn a(x: Missing) { }\n}\n"),
              (std::pair<Diagnostics, bool>{{duplicate("main", 3)}, false}));
}

// ----- Impls -----

TEST(NamesSignatures, ImplMethodClashesWithABodyMethod) {
    const Checked checked = check_one(std::string{kInterfaceAndStruct} +
                                      "impl I for S {\n    fn f() -> u8 {\n        return 2\n"
                                      "    }\n}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 10)}));
    EXPECT_EQ(related(checked), (Related{{"main", 5U}}));
    EXPECT_FALSE(checked.resolution.signatures_rejected);
}

TEST(NamesSignatures, ClashAcrossFilesIsReportedAtTheLaterInDiagnosticOrder) {
    const Checked checked =
        check({{.path = "a",
                .text = "import b.{S, Show}\n\nimpl Show for S {\n    fn show() -> u8 {\n"
                        "        return 1\n    }\n}\n"},
               {.path = "b",
                .text = "pub interface Show {\n    fn show() -> u8\n}\npub struct S {\n"
                        "    fn show() -> u8 {\n        return 2\n    }\n}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("b", 5)}));
    EXPECT_EQ(related(checked), (Related{{"a", 4U}}));
}

TEST(NamesSignatures, ImplBeforeTheStructMakesTheBodyMethodTheDuplicate) {
    const Checked checked = check_one("interface I { }\nimpl I for S {\n    fn f() { }\n}\n"
                                      "struct S {\n    fn f(x: Missing) { }\n}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 6)}));
    EXPECT_EQ(related(checked), (Related{{"main", 3U}}));
}

TEST(NamesSignatures, FieldThatAnEarlierImplReplacesRejectsTheSignature) {
    const Checked checked = check(
        {{.path = "a",
          .text = "import b.{S, I}\n\nimpl I for S {\n    fn n() -> u8 {\n        return 1\n"
                  "    }\n}\n"},
         {.path = "b",
          .text = "pub interface I {\n    fn n() -> u8\n}\npub struct S {\n    n: u8,\n}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("b", 5)}));
    EXPECT_TRUE(checked.resolution.signatures_rejected);
}

TEST(NamesSignatures, ImplsOfTypeArgumentTargetsDoNotClash) {
    const Checked checked = check_one("interface Show {\n    fn show() -> u8\n}\n"
                                      "struct Box<T> {\n    value: T,\n}\n"
                                      "impl Show for Box<u8> {\n    fn show() -> u8 {\n"
                                      "        return 1\n    }\n}\n"
                                      "impl Show for Box<u16> {\n    fn show() -> u8 {\n"
                                      "        return 2\n    }\n}\n"
                                      "type B = Box<u8>\n"
                                      "impl Show for B {\n    fn show() -> u8 {\n"
                                      "        return 3\n    }\n}\n"
                                      "impl Show for [u8; 4] {\n    fn len() -> u8 {\n"
                                      "        return 4\n    }\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
}

TEST(NamesSignatures, ImplMayPrecedeTheAliasItUses) {
    const Checked checked = check_one(std::string{kInterfaceAndStruct} +
                                      "impl I for A {\n    fn f() -> u8 {\n        return 1\n"
                                      "    }\n}\ntype A = S\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 10)}));
}

TEST(NamesSignatures, ImplReachesAnAliasOfAModuleThatSortsLater) {
    const Checked checked = check(
        {{.path = "a",
          .text = "import b.{A, I}\n\nimpl I for A {\n    pub fn f() -> u8 {\n        return 1\n"
                  "    }\n}\n"},
         {.path = "b",
          .text = "pub struct S {\n    pub fn f() -> u8 {\n        return 1\n    }\n}\n"
                  "pub type A = S\npub interface I {\n    fn f() -> u8\n}\n"}});
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("b", 2)}));
    EXPECT_EQ(related(checked), (Related{{"a", 4U}}));
}

TEST(NamesSignatures, ImplForABuiltinTypeAddsAndClashes) {
    // The method is added: a call through a value of the built-in type finds it, as the method of
    // that impl, owned by the built-in type, with the visibility that it was written with.
    const Checked added = check_one("interface Show {\n    fn show() -> u8\n}\nimpl Show for u8 {\n"
                                    "    pub fn show() -> u8 {\n        return 1\n    }\n}\n"
                                    "fn f(x: u8) -> u8 {\n    return x.show()\n}\n");
    EXPECT_EQ(reported(added), Diagnostics{});
    const Symbol& show = resolved(added, use_of(added, "main", "show", 2));
    EXPECT_EQ(show.kind, SymbolKind::method);
    EXPECT_TRUE(show.is_pub);
    EXPECT_FALSE(show.is_static);
    ASSERT_TRUE(show.parent.has_value());
    const Symbol& owner = nex::names::symbol(added.resolution, *show.parent);
    EXPECT_EQ(owner.kind, SymbolKind::builtin_type);
    EXPECT_EQ(owner.name, "u8");
    EXPECT_EQ(show.module, std::optional{ModuleId{}});
    // It is the method that the impl declares, not the signature of the interface.
    ASSERT_TRUE(show.name_span.has_value());
    EXPECT_EQ(added.map.locate(show.name_span->file, show.name_span->begin)
                  .value_or(nex::LineColumn{})
                  .line,
              5U);
    // A method that the built-in type has not, here too, is a mistake.
    EXPECT_EQ(reported(check_one("interface Show {\n    fn show() -> u8\n}\nimpl Show for u8 {\n"
                                 "    fn show() -> u8 {\n        return 1\n    }\n}\n"
                                 "fn f(x: u8) -> u8 {\n    return x.hide()\n}\n")),
              Diagnostics{unresolved("main", 10)});
    const Checked checked =
        check_one("interface Measure {\n    fn len() -> usize\n}\nimpl Measure for str {\n"
                  "    fn len() -> usize {\n        return 1\n    }\n}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 5)}));
    EXPECT_EQ(related(checked), Related{});
}

TEST(NamesSignatures, ImplWithAnUnknownTargetStillResolvesItsMethods) {
    const Checked checked = check_one("interface I { }\nimpl I for Missing {\n"
                                      "    fn f(x: Unknown) { }\n}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 2), unresolved("main", 3)}));
    EXPECT_TRUE(checked.resolution.signatures_rejected);
}

// ----- Attributes -----

TEST(NamesSignatures, UnknownAttributeIsNx0301AtItsName) {
    // The corpus case unknown_attribute, without its header.
    const Checked item = check_one("@no_such_attribute\nstruct Header { length: u8 }\n");
    EXPECT_EQ(reported(item), (Diagnostics{unresolved("main", 1)}));
    EXPECT_EQ(use_of(item, "main", "no_such_attribute").kind, UseKind::attribute);
    EXPECT_FALSE(item.resolution.signatures_rejected);
    EXPECT_EQ(checked_signature("struct S {\n    @bogus\n    a: u8,\n}\n"), accepted_with(2));
    EXPECT_EQ(checked_signature("struct S {\n    @bogus\n    fn f() { }\n}\n"), accepted_with(2));
    EXPECT_EQ(checked_signature("@bogus\ntest \"t\" { }\n"), accepted_with(1));
}

TEST(NamesSignatures, KnownAttributesAndTheirArgumentsAreAccepted) {
    const Checked checked =
        check_one("@repr(C)\nstruct H { a: u8 }\n@export(C, nothing, 1, \"x\")\nfn f() { }\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "repr")).kind, SymbolKind::attribute);
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "export")).kind, SymbolKind::attribute);
}

// ----- What is left to later slices -----

TEST(NamesSignatures, FromClauseIsNotLookedUp) {
    EXPECT_EQ(reported(check_one("fn pick(a: View<u8>, b: View<u8>) -> View<u8> from nothing {\n"
                                 "    return a\n}\n")),
              Diagnostics{});
}

// ----- What stage 7 reads -----

TEST(NamesSignatures, FunctionInformationDescribesAMethodAndAFunction) {
    const Checked checked = check_one("struct Box<T> {\n"
                                      "    value: T,\n"
                                      "    edit fn set<U>(u: U, t: T) { }\n"
                                      "    static fn make() { }\n"
                                      "}\n"
                                      "interface I { }\n"
                                      "impl I for Box<u8> {\n"
                                      "    fn show() { }\n"
                                      "}\n"
                                      "fn free(a: u8) { }\n");
    const detail::Context context = through_signatures(checked);
    // Functions are numbered in the order of the source.
    std::vector<std::string> functions;
    functions.reserve(4);
    for (std::uint32_t index = 0; index < 4; ++index) {
        functions.push_back(
            described(context, detail::fn_info(context, ModuleId{}, nex::FnId{.index = index})));
    }
    EXPECT_EQ(functions, (std::vector<std::string>{
                             "set(u, t)<T, U> type=Box self=self", "make()<T> type=Box self=-",
                             "show()<> type=Box self=self generic", "free(a)<> type=- self=-"}));
}

TEST(NamesSignatures, DuplicateMethodHasNoFunctionInformation) {
    const Checked checked = check_one("struct S {\n    fn f() { }\n    fn f() { }\n}\n");
    const detail::Context context = through_signatures(checked);
    EXPECT_TRUE(detail::fn_info(context, ModuleId{}, nex::FnId{.index = 0}).has_value());
    EXPECT_FALSE(detail::fn_info(context, ModuleId{}, nex::FnId{.index = 1}).has_value());
}

// Impls of an alias with type arguments, of an array, of a plain struct and of an unknown type.
constexpr std::string_view kImpls{"interface I { }\n"
                                  "struct Box<T> {\n    value: T,\n}\n"
                                  "type A = View<f32>\n"
                                  "impl I for A {\n    fn show() { }\n}\n"
                                  "impl I for [u8; 4] {\n    fn sum() { }\n}\n"
                                  "impl I for Box {\n    fn plain() { }\n}\n"
                                  "impl I for Missing {\n    fn lost() { }\n}\n"};

// An array is not yet a type with its own member names (a limitation until slice 5), and no two
// arrays are one type: the same method twice, on one array or on two, and a method named like a
// built-in member, are all left alone.
TEST(NamesSignatures, ArrayImplsStayOutsideTheMemberNamespace) {
    const Checked checked = check_one("interface I { }\n"
                                      "interface J { }\n"
                                      "impl I for [u8; 4] {\n    fn show() { }\n}\n"
                                      "impl J for [u8; 4] {\n    fn show() { }\n}\n"
                                      "impl I for [u8; 8] {\n    fn show() { }\n}\n"
                                      "impl I for [u16; 4] {\n    fn len() { }\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
}

TEST(NamesSignatures, ImplTargetsAreTheirBaseTypes) {
    const Checked checked = check_one(std::string{kImpls});
    const detail::Context context = through_signatures(checked);
    std::vector<std::string> targets;
    targets.reserve(4);
    for (std::uint32_t index = 0; index < 4; ++index) {
        targets.push_back(name_of(
            context, detail::impl_target(context, ModuleId{}, nex::ImplId{.index = index})));
    }
    EXPECT_EQ(targets, (std::vector<std::string>{"View", "[T; n]", "Box", "-"}));
}

TEST(NamesSignatures, OnlyGenericImplsSupplyNamesOutsideTheMembers) {
    const Checked checked = check_one(std::string{kImpls});
    const detail::Context context = through_signatures(checked);
    const auto supplies = [&context](std::uint32_t impl, std::string_view name) {
        const SymbolId type = detail::impl_target(context, ModuleId{}, nex::ImplId{.index = impl})
                                  .value_or(SymbolId{});
        return std::pair{detail::generic_impl_supplies(context, type, name),
                         detail::member_of(context, type, name).has_value()};
    };
    // Whether a generic impl supplies the name, and whether it is a member.
    EXPECT_EQ(supplies(0, "show"), (std::pair{true, false}));
    EXPECT_EQ(supplies(1, "sum"), (std::pair{true, false}));
    EXPECT_EQ(supplies(2, "plain"), (std::pair{false, true}));
}

TEST(NamesSignatures, PendingLengthsCarryThePlacementOfTheirType) {
    const Checked checked = check_one("const n: [u8; 1] = 0\n"
                                      "fn f(a: [[u8; 2]; 3]) { }\n");
    const detail::Context context = through_signatures(checked);
    std::vector<std::pair<std::string_view, detail::Placement>> lengths;
    for (const detail::PendingLength& pending : detail::pending_lengths(context)) {
        const nex::SyntaxTree& syntax = detail::tree(context, pending.module);
        lengths.emplace_back(
            detail::spelling(context, pending.module, syntax.expr(pending.length).span),
            pending.placement);
    }
    EXPECT_EQ(lengths, (std::vector<std::pair<std::string_view, detail::Placement>>{
                           {"1", detail::Placement::other},
                           {"2", detail::Placement::signature},
                           {"3", detail::Placement::signature}}));
}

TEST(NamesSignatures, AliasesAreFollowedToTheLastWrittenType) {
    const Checked checked = check_one("type A = B\ntype B = Option<u8>\n");
    const detail::Context context = through_signatures(checked);
    const std::optional<detail::AliasEnd> end =
        detail::follow_aliases(context, declared_in_main(context, "A"));
    ASSERT_TRUE(end);
    EXPECT_EQ(name_of(context, end->type), "Option");
    // The node is the written type of B.
    EXPECT_EQ(detail::spelling(context, end->module,
                               detail::tree(context, end->module).type(end->node).span),
              "Option<u8>");
    EXPECT_EQ(name_of(context, detail::named_type_symbol(context, end->module, end->node)),
              "Option");
}

TEST(NamesSignatures, AliasChainsEndAtAnArrayACycleOrAnUnknownName) {
    const Checked checked =
        check_one("type C = [u8; 4]\ntype D = E\ntype E = D\ntype F = Missing\n");
    const detail::Context context = through_signatures(checked);
    const auto followed = [&context](std::string_view name) {
        return detail::follow_aliases(context, declared_in_main(context, name))
            .transform(
                [&context](const detail::AliasEnd& end) { return name_of(context, end.type); });
    };
    EXPECT_EQ(followed("C"), "[T; n]");
    EXPECT_EQ(followed("D"), std::nullopt);
    EXPECT_EQ(followed("F"), std::nullopt);
}

TEST(NamesSignatures, AliasChainsThatMeetComeToTheSameEnd) {
    const Checked checked = check_one("struct S { }\ntype A = C\ntype B = C\ntype C = S\n"
                                      "type T = D\ntype D = E\ntype E = D\n");
    const detail::Context context = through_signatures(checked);
    const auto followed = [&context](std::string_view name) {
        return detail::follow_aliases(context, declared_in_main(context, name))
            .transform(
                [&context](const detail::AliasEnd& end) { return name_of(context, end.type); });
    };
    EXPECT_EQ(followed("A"), "S");
    EXPECT_EQ(followed("B"), "S");
    EXPECT_EQ(followed("C"), "S");
    EXPECT_EQ(followed("T"), std::nullopt);
    EXPECT_EQ(followed("E"), std::nullopt);
    // A declaration that is no alias has no end.
    EXPECT_EQ(followed("S"), std::nullopt);
}

// The type arguments may sit on any link of an alias chain, not only on the written target or on
// its end: each instantiation has its own `show`.
TEST(NamesSignatures, TypeArgumentsOnAMiddleLinkOfAnAliasChainKeepTheImplsApart) {
    EXPECT_EQ(reported(check_one("interface Show {\n    fn show() -> usize\n}\n"
                                 "type Vw = View\n"
                                 "type I16 = Vw<i16>\n"
                                 "type I32 = Vw<i32>\n"
                                 "type I32b = I32\n"
                                 "impl Show for I16 {\n    fn show() -> usize {\n"
                                 "        return 5\n    }\n}\n"
                                 "impl Show for I32b {\n    fn show() -> usize {\n"
                                 "        return 6\n    }\n}\n")),
              Diagnostics{});
}

TEST(NamesSignatures, TypeArgumentsOfAChainAcrossModulesKeepTheImplsApart) {
    const Checked checked = check(
        {{.path = "main",
          .text = "import other.{Mid, Vw}\n"
                  "interface Show {\n    fn show() -> usize\n}\n"
                  "type Near = Mid\n"
                  "type Half = Vw<i16>\n"
                  "type Plain = Half\n"
                  "impl Show for Near {\n    fn show() -> usize {\n        return 5\n    }\n}\n"
                  "impl Show for Plain {\n    fn show() -> usize {\n        return 6\n    }\n}\n"},
         {.path = "other",
          .text = "pub type Vw = View\npub type Far = Vw<i32>\n"
                  "pub type Mid = Far\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{});
}

// A link with no type arguments below one with them changes nothing: the chain is still generic.
TEST(NamesSignatures, AChainWithoutTypeArgumentsStaysInTheMemberNamespace) {
    const Checked checked =
        check_one(std::string{kInterfaceAndStruct} +
                  "type A = S\ntype B = A\nimpl I for B {\n    fn f() -> u8 {\n        return 1\n"
                  "    }\n}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 12)}));
}

// ----- The first declaration that each duplicate member names -----

namespace {

// Every diagnostic as "<module>:<line> -> <module>:<line>" of its first related location, or "none"
// when it has none.
[[nodiscard]] std::vector<std::string> duplicate_links(const Checked& checked) {
    const auto place = [&checked](const nex::Span span) {
        std::string module{"?"};
        for (const nex::names::ParsedModule& parsed : checked.package.modules) {
            if (parsed.tree.file() == span.file) {
                module = parsed.path;
            }
        }
        const auto at = checked.map.locate(span.file, span.begin);
        return std::format("{}:{}", module, at.value_or(nex::LineColumn{}).line);
    };
    std::vector<std::string> all;
    for (const nex::Diagnostic& diagnostic : checked.resolution.diagnostics) {
        const auto* primary = std::get_if<nex::Span>(&diagnostic.primary);
        if (primary == nullptr) {
            all.emplace_back("no span");
            continue;
        }
        all.push_back(std::format("{} -> {}", place(*primary),
                                  diagnostic.related.empty() ? std::string{"none"}
                                                             : place(diagnostic.related[0].span)));
    }
    return all;
}

using Links = std::vector<std::string>;

}  // namespace

// The reviewer's reproduction: the earlier impl method replaces the winner after the collision of
// the two body methods was found, and both duplicates must name the impl method.
TEST(NamesSignatures, EveryDuplicateMemberNamesTheImplMethodThatHoldsTheName) {
    const Checked checked = check_one("interface I { }\n"
                                      "impl I for S {\n"
                                      "    fn f() { }\n"
                                      "}\n"
                                      "struct S {\n"
                                      "    fn f() { }\n"
                                      "    fn f() { }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 6), duplicate("main", 7)}));
    EXPECT_EQ(duplicate_links(checked), (Links{"main:6 -> main:3", "main:7 -> main:3"}));
    EXPECT_FALSE(checked.resolution.signatures_rejected);
}

TEST(NamesSignatures, ThreeBodyMethodsInAnotherFileAllNameTheImplMethod) {
    const std::string supplier{"import b.{S, I}\n"
                               "\n"
                               "impl I for S {\n"
                               "    fn f() { }\n"
                               "}\n"};
    const std::string owner{"pub interface I { }\n"
                            "pub struct S {\n"
                            "    fn f() { }\n"
                            "    fn f() { }\n"
                            "    fn f() { }\n"
                            "}\n"};
    const Checked checked = check({{.path = "a", .text = supplier}, {.path = "b", .text = owner}});
    EXPECT_EQ(reported(checked),
              (Diagnostics{duplicate("b", 3), duplicate("b", 4), duplicate("b", 5)}));
    EXPECT_EQ(duplicate_links(checked), (Links{"b:3 -> a:4", "b:4 -> a:4", "b:5 -> a:4"}));
    // The same package with its modules given in the reverse order, and under other names.
    const Checked reversed = check({{.path = "b", .text = owner}, {.path = "a", .text = supplier}});
    EXPECT_EQ(duplicate_links(reversed), duplicate_links(checked));
    const Checked renamed =
        check({{.path = "m", .text = "import n.{S, I}\n\nimpl I for S {\n    fn f() { }\n}\n"},
               {.path = "n", .text = owner}});
    EXPECT_EQ(duplicate_links(renamed), (Links{"n:3 -> m:4", "n:4 -> m:4", "n:5 -> m:4"}));
}

// Two impls add the same method to one type, and the type has two methods of that name too:
// wherever the three modules sort, every duplicate names the first one in diagnostic order.
TEST(NamesSignatures, TwoImplsAndTwoBodyMethodsNameTheFirstInDiagnosticOrder) {
    const auto impl = [](std::string_view home) {
        return std::format("import {0}.{{S, I}}\n\nimpl I for S {{\n    fn f() {{ }}\n}}\n", home);
    };
    const std::string type{"pub interface I { }\n"
                           "pub struct S {\n"
                           "    fn f() { }\n"
                           "    fn f() { }\n"
                           "}\n"};
    // The type in the middle: the impl of "a" holds the name.
    const Checked middle = check({{.path = "c", .text = impl("b")},
                                  {.path = "b", .text = type},
                                  {.path = "a", .text = impl("b")}});
    EXPECT_EQ(duplicate_links(middle), (Links{"b:3 -> a:4", "b:4 -> a:4", "c:4 -> a:4"}));
    // The type first: its first body method holds the name.
    const Checked first = check({{.path = "c", .text = impl("a")},
                                 {.path = "a", .text = type},
                                 {.path = "b", .text = impl("a")}});
    EXPECT_EQ(duplicate_links(first), (Links{"a:4 -> a:3", "b:4 -> a:3", "c:4 -> a:3"}));
    // The type last.
    const Checked last = check({{.path = "a", .text = impl("c")},
                                {.path = "c", .text = type},
                                {.path = "b", .text = impl("c")}});
    EXPECT_EQ(duplicate_links(last), (Links{"b:4 -> a:4", "c:3 -> a:4", "c:4 -> a:4"}));
}

TEST(NamesSignatures, FieldAndMethodThatAnEarlierImplDisplacesNameTheImplMethod) {
    const Checked checked = check_one("interface I { }\n"
                                      "impl I for S {\n"
                                      "    fn x() { }\n"
                                      "}\n"
                                      "struct S {\n"
                                      "    x: u8,\n"
                                      "    fn x() { }\n"
                                      "    x: u16,\n"
                                      "}\n");
    EXPECT_EQ(reported(checked),
              (Diagnostics{duplicate("main", 6), duplicate("main", 7), duplicate("main", 8)}));
    EXPECT_EQ(duplicate_links(checked),
              (Links{"main:6 -> main:3", "main:7 -> main:3", "main:8 -> main:3"}));
    EXPECT_TRUE(checked.resolution.signatures_rejected);
}

TEST(NamesSignatures, EnumCaseThatAnEarlierImplDisplacesIsNamedByTheImplMethod) {
    const Checked checked = check_one("interface I { }\n"
                                      "impl I for E {\n"
                                      "    fn a() { }\n"
                                      "}\n"
                                      "enum E { a, b, a }\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 5), duplicate("main", 5)}));
    EXPECT_EQ(duplicate_links(checked), (Links{"main:5 -> main:3", "main:5 -> main:3"}));
    EXPECT_FALSE(checked.resolution.signatures_rejected);
}

TEST(NamesSignatures, DuplicatesOfABuiltInMemberHaveNoRelatedLocation) {
    const Checked checked = check_one("interface Measure { }\n"
                                      "impl Measure for str {\n"
                                      "    fn len() -> usize {\n"
                                      "        return 1\n"
                                      "    }\n"
                                      "}\n"
                                      "impl Measure for str {\n"
                                      "    fn len() -> usize {\n"
                                      "        return 2\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{duplicate("main", 3), duplicate("main", 8)}));
    EXPECT_EQ(duplicate_links(checked), (Links{"main:3 -> none", "main:8 -> none"}));
}

// A duplicate that nothing displaces keeps naming the first declaration, as before.
TEST(NamesSignatures, DuplicatesWithoutAnImplNameTheFirstBodyMember) {
    const Checked checked = check_one("struct S {\n"
                                      "    a: u8,\n"
                                      "    fn a() { }\n"
                                      "    a: u16,\n"
                                      "}\n");
    EXPECT_EQ(duplicate_links(checked), (Links{"main:3 -> main:2", "main:4 -> main:2"}));
}

// A member of an inferred constant in an array length is part of the signature, so a miss there
// stops the check before any body, also when the report limit keeps nothing.
TEST(NamesSignatures, MemberOfAnInferredConstantInASignatureLengthRejectsTheSignature) {
    constexpr std::string_view kText{"struct S {\n"
                                     "    n: u8,\n"
                                     "}\n"
                                     "const v = S { n: 1 }\n"
                                     "fn f(p: [u8; v.nope]) {\n"
                                     "    bad()\n"
                                     "}\n"
                                     "fn g(p: [u8; v.nope]) {\n"
                                     "    let x = v.nope\n"
                                     "}\n"};
    const Checked checked = check_one(std::string{kText});
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 5)});
    EXPECT_TRUE(checked.resolution.signatures_rejected);
    const auto body = static_cast<std::uint32_t>(kText.find("bad"));
    EXPECT_FALSE(nex::names::use_at(checked.resolution.modules.front(), body).has_value());

    const Checked capped = check({{.path = "main", .text = std::string{kText}}}, false, 0);
    EXPECT_TRUE(capped.resolution.signatures_rejected);
    EXPECT_FALSE(nex::names::use_at(capped.resolution.modules.front(), body).has_value());
}

// A member that the type has is found in a length, and nothing is reported or deferred.
TEST(NamesSignatures, MemberOfAnInferredConstantInASignatureLengthResolves) {
    const Checked checked = check_one("struct S {\n"
                                      "    n: u8,\n"
                                      "}\n"
                                      "const v = w\n"
                                      "const w = S { n: 1 }\n"
                                      "fn f(p: [u8; v.n]) {}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_TRUE(checked.resolution.deferred.empty());
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "n", 2)).kind, SymbolKind::field);
}
