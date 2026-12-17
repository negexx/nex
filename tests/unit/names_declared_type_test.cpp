// Declared types (slice 4 spec, Declared types and Dot lookup, value rows): where the type of a
// value is known from, what a member of it finds, and what is deferred without a diagnostic. The
// last tests are about the order in which the constants are walked.
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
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
using nex::names::DeferReason;
using nex::names::Symbol;
using nex::names::SymbolKind;
using Diagnostics = std::vector<Reported>;

[[nodiscard]] Reported unresolved(std::uint64_t line, std::string module = "main") {
    return Reported{
        .code = nex::names::kUnresolvedName.text(), .module = std::move(module), .line = line};
}

[[nodiscard]] Reported private_item(std::uint64_t line, std::string module = "main") {
    return Reported{
        .code = nex::names::kPrivateItem.text(), .module = std::move(module), .line = line};
}

// The name of the type that declares the member at the use; empty when it has none.
[[nodiscard]] std::string owner_of(const Checked& checked, std::string_view needle,
                                   std::size_t occurrence = 0, std::string_view module = "main") {
    const Symbol& member = resolved(checked, use_of(checked, module, needle, occurrence));
    if (!member.parent) {
        return {};
    }
    return nex::names::symbol(checked.resolution, *member.parent).name;
}

constexpr std::string_view kFileImport{"import std.fs.{File, IoError}\n"};

}  // namespace

TEST(NamesDeclaredTypes, FileCloseAfterOpenWithQuestionMark) {
    const Checked checked = check_one("import std.fs.{File, IoError}\n"
                                      "\n"
                                      "fn main() throws(IoError) {\n"
                                      "    let file = File.open(\"records.bin\")?\n"
                                      "    file.close()?\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "close")).kind, SymbolKind::method);
    EXPECT_EQ(owner_of(checked, "close"), "File");
}

TEST(NamesDeclaredTypes, IoErrorWithoutItsImportIsOneNx0301) {
    const Checked checked = check_one("fn main() throws(IoError) {\n"
                                      "    let file = File.open(\"records.bin\")?\n"
                                      "    file.close()?\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved(1)});
    EXPECT_TRUE(checked.resolution.signatures_rejected);
}

TEST(NamesDeclaredTypes, StaticFnThroughAValueIsNx0301) {
    const Checked checked = check_one("import std.fs.{File, IoError}\n"
                                      "\n"
                                      "fn open_again(file: File) throws(IoError) {\n"
                                      "    let other = file.open(\"x.bin\")?\n"
                                      "    other.close()?\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved(4)});
    EXPECT_EQ(deferred_reason(checked, "main", "close"), DeferReason::unknown_receiver);
}

TEST(NamesDeclaredTypes, EachSourceOfAKnownType) {
    // A written annotation.
    const Checked annotation = check_one("fn f(x: View<u8>) {\n"
                                         "    let v: View<u8> = x[0..]\n"
                                         "    print(v.len)\n"
                                         "}\n");
    EXPECT_EQ(reported(annotation), Diagnostics{});
    EXPECT_EQ(owner_of(annotation, "len"), "View");

    // self and a bare field name.
    const Checked self = check_one("struct C {\n"
                                   "    count: usize,\n"
                                   "    bytes: View<u8>,\n"
                                   "    fn size() -> usize {\n"
                                   "        return self.count + bytes.len\n"
                                   "    }\n"
                                   "}\n");
    EXPECT_EQ(reported(self), Diagnostics{});
    EXPECT_EQ(owner_of(self, "count", 1), "C");
    EXPECT_EQ(owner_of(self, "len"), "View");

    // A field of a value of known type.
    const Checked field = check_one("struct Pair {\n"
                                    "    first: Buffer<u8>,\n"
                                    "}\n"
                                    "fn f(pair: Pair) {\n"
                                    "    print(pair.first.len)\n"
                                    "}\n");
    EXPECT_EQ(reported(field), Diagnostics{});
    EXPECT_EQ(owner_of(field, "len"), "Buffer");

    // A struct literal.
    const Checked literal = check_one("struct C {\n"
                                      "    count: usize,\n"
                                      "    edit fn reset() {\n"
                                      "    }\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    var c = C { count: 1 }\n"
                                      "    c.reset()\n"
                                      "}\n");
    EXPECT_EQ(reported(literal), Diagnostics{});
    EXPECT_EQ(owner_of(literal, "reset", 1), "C");

    // The declared result of a method and, through "?", of a function with throws.
    const Checked calls = check_one("enum E {\n"
                                    "    bad,\n"
                                    "}\n"
                                    "struct Frame {\n"
                                    "    bytes: View<u8>,\n"
                                    "    fn body() -> View<u8> {\n"
                                    "        return bytes\n"
                                    "    }\n"
                                    "}\n"
                                    "fn payload(input: View<u8>) -> View<u8> throws(E) {\n"
                                    "    return input\n"
                                    "}\n"
                                    "fn f(frame: Frame, x: View<u8>) throws(E) {\n"
                                    "    print(frame.body().len)\n"
                                    "    print(payload(x)?.len)\n"
                                    "    print((payload(x))?.len)\n"
                                    "}\n");
    EXPECT_EQ(reported(calls), Diagnostics{});
    EXPECT_EQ(owner_of(calls, "len", 0), "View");
    EXPECT_EQ(owner_of(calls, "len", 1), "View");
    EXPECT_EQ(owner_of(calls, "len", 2), "View");

    // "?" on a value of declared type Result<T, E>, written directly or through an alias.
    const Checked result = check_one(std::string{kFileImport} +
                                     "type Opened = Result<File, IoError>\n"
                                     "fn f(r: Result<File, IoError>, s: Opened) throws(IoError) {\n"
                                     "    let a = r?\n"
                                     "    a.close()?\n"
                                     "    let b = s?\n"
                                     "    b.close()?\n"
                                     "}\n");
    EXPECT_EQ(reported(result), Diagnostics{});
    EXPECT_EQ(owner_of(result, "close", 0), "File");
    EXPECT_EQ(owner_of(result, "close", 1), "File");

    // A numeric conversion: a number has no members.
    const Checked conversion = check_one("fn f(b: u8) {\n"
                                         "    let n = usize(b)\n"
                                         "    print(n.bits)\n"
                                         "}\n");
    EXPECT_EQ(reported(conversion), Diagnostics{unresolved(3)});

    // A binding and a constant without annotation, and parentheses.
    const Checked inferred =
        check_one(std::string{kFileImport} + "struct C {\n"
                                             "    count: usize,\n"
                                             "}\n"
                                             "const origin = (C { count: 0 })\n"
                                             "fn f(file: File) throws(IoError) {\n"
                                             "    let a = (file)\n"
                                             "    a.close()?\n"
                                             "    print(origin.count)\n"
                                             "}\n");
    EXPECT_EQ(reported(inferred), Diagnostics{});
    EXPECT_EQ(owner_of(inferred, "close"), "File");
    EXPECT_EQ(owner_of(inferred, "count", 2), "C");
}

TEST(NamesDeclaredTypes, UnknownSourcesDeferWithUnknownReceiver) {
    const Checked checked = check_one("fn g() -> u8 {\n"
                                      "    return 1\n"
                                      "}\n"
                                      "fn f(x: View<u8>, p: Option<u8>) {\n"
                                      "    print(\"abc\".a1)\n"
                                      "    print(x[0].a2)\n"
                                      "    print(x[0..].a3)\n"
                                      "    print((x.len + 1).a4)\n"
                                      "    let c = g() catch 0\n"
                                      "    print(c.a5)\n"
                                      "    let m = match p {\n"
                                      "        _ => x,\n"
                                      "    }\n"
                                      "    print(m.a6)\n"
                                      "    let a = [1, 2]\n"
                                      "    print(a.a7)\n"
                                      "    for i in 0..3 {\n"
                                      "        print(i.a8)\n"
                                      "    }\n"
                                      "    let d = g() catch |e| e.a9\n"
                                      "    match p {\n"
                                      "        .some(v) => print(v.b1),\n"
                                      "        other => print(other.b2),\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    for (const std::string_view member :
         {"a1", "a2", "a3", "a4", "a5", "a6", "a7", "a8", "a9", "b1", "b2"}) {
        EXPECT_EQ(deferred_reason(checked, "main", member), DeferReason::unknown_receiver)
            << member;
    }
}

TEST(NamesDeclaredTypes, ResultValueMemberIsDeferred) {
    const Checked checked = check_one("enum E {\n"
                                      "    bad,\n"
                                      "}\n"
                                      "fn payload(x: View<u8>) -> View<u8> throws(E) {\n"
                                      "    return x\n"
                                      "}\n"
                                      "fn f(x: View<u8>, p: Result<u8, E>) {\n"
                                      "    let r = payload(x)\n"
                                      "    print(r.len)\n"
                                      "    print(p.len)\n"
                                      "    print(payload(x).len)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "len", 0), DeferReason::result_value);
    EXPECT_EQ(deferred_reason(checked, "main", "len", 1), DeferReason::result_value);
    EXPECT_EQ(deferred_reason(checked, "main", "len", 2), DeferReason::result_value);
}

TEST(NamesDeclaredTypes, GenericValueMemberIsDeferred) {
    const Checked checked = check_one("fn f<T>(x: T) {\n    print(x.len)\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "len"), DeferReason::generic_type);
}

TEST(NamesDeclaredTypes, AliasesAreFollowedAndCyclesAreQuiet) {
    const Checked checked = check_one("type Bytes = View<u8>\n"
                                      "type A = B\n"
                                      "type B = A\n"
                                      "fn f(b: Bytes, x: A) {\n"
                                      "    print(b.len)\n"
                                      "    print(x.len)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(owner_of(checked, "len", 0), "View");
    EXPECT_EQ(deferred_reason(checked, "main", "len", 1), DeferReason::unknown_receiver);
}

TEST(NamesDeclaredTypes, UnknownMemberOfABuiltinValueIsNx0301) {
    const Checked checked = check_one("fn f(s: str) -> usize {\n    return s.size\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved(2)});
}

TEST(NamesDeclaredTypes, StaticFnAndCaseThroughAValueAreNx0301) {
    const Checked checked = check_one("struct C {\n"
                                      "    static fn make() {\n"
                                      "    }\n"
                                      "}\n"
                                      "enum DecodeError {\n"
                                      "    truncated,\n"
                                      "}\n"
                                      "fn f(c: C, e: DecodeError) {\n"
                                      "    c.make()\n"
                                      "    print(e.truncated)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved(9), unresolved(10)}));
    ASSERT_EQ(checked.resolution.diagnostics.size(), 2U);
    EXPECT_EQ(checked.resolution.diagnostics.front().message,
              "`make` is a static fn and takes no receiver");
    EXPECT_EQ(checked.resolution.diagnostics.back().message,
              "`truncated` is a case and needs its type");
}

TEST(NamesDeclaredTypes, HeaderResultNeedsNoImport) {
    const std::string main{"import api\n"
                           "\n"
                           "fn main() {\n"
                           "    let h = api.parse([1])\n"
                           "    print(h.length)\n"
                           "}\n"};
    const Checked checked =
        check({{.path = "header", .text = "pub struct Header { pub length: u8 }\n"},
               {.path = "api",
                .text = "import header.{Header}\n"
                        "\n"
                        "pub fn parse(input: View<u8>) -> Header {\n"
                        "    return Header { length: input[0] }\n"
                        "}\n"},
               {.path = "main", .text = main}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "length")).kind, SymbolKind::field);
    EXPECT_EQ(owner_of(checked, "length"), "Header");

    const Checked hidden = check({{.path = "header", .text = "pub struct Header { length: u8 }\n"},
                                  {.path = "api",
                                   .text = "import header.{Header}\n"
                                           "\n"
                                           "pub fn parse(h: Header) -> Header {\n"
                                           "    return h\n"
                                           "}\n"},
                                  {.path = "main", .text = main}});
    EXPECT_EQ(reported(hidden), Diagnostics{private_item(5)});
    ASSERT_EQ(hidden.resolution.diagnostics.size(), 1U);
    EXPECT_EQ(hidden.resolution.diagnostics.front().related.size(), 1U);
}

TEST(NamesDeclaredTypes, MemberOnlyAGenericImplSuppliesIsDeferred) {
    const Checked checked = check_one("struct Box<T> {\n"
                                      "    value: T,\n"
                                      "}\n"
                                      "interface Show {\n"
                                      "    fn show()\n"
                                      "}\n"
                                      "impl Show for Box<u8> {\n"
                                      "    fn show() {\n"
                                      "    }\n"
                                      "}\n"
                                      "fn f(b: Box<u8>) {\n"
                                      "    b.show()\n"
                                      "    print(b.nothing)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved(13)});
    EXPECT_EQ(deferred_reason(checked, "main", "show", 2), DeferReason::generic_type);
}

TEST(NamesDeclaredTypes, InterfaceValueMemberIsDeferred) {
    const Checked checked = check_one("interface Show {\n"
                                      "    fn show()\n"
                                      "}\n"
                                      "fn f(x: Show) {\n"
                                      "    x.show()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "show", 1), DeferReason::unknown_receiver);
}

TEST(NamesDeclaredTypes, CyclicConstantsAreQuiet) {
    const Checked checked = check_one("const a = b\n"
                                      "const b = a\n"
                                      "fn f() {\n"
                                      "    print(a.x)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "x"), DeferReason::unknown_receiver);
}

TEST(NamesDeclaredTypes, ConstantFromAMethodCallOfALaterConstant) {
    const Checked checked = check_one("struct S {\n"
                                      "    n: u8,\n"
                                      "    fn make() -> S {\n"
                                      "        return self\n"
                                      "    }\n"
                                      "}\n"
                                      "const a = b.make()\n"
                                      "const b = S { n: 1 }\n"
                                      "fn f() {\n"
                                      "    print(a.n)\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "n", 2)).kind, SymbolKind::field);
}

TEST(NamesDeclaredTypes, ConstantOrderFollowsModulesAndImports) {
    const Checked checked = check({{.path = "a",
                                    .text = "import z\n"
                                            "import z.{b}\n"
                                            "const x = z.b.make()\n"
                                            "const y = (b.make()).make()\n"
                                            "fn f() {\n"
                                            "    print(x.n)\n"
                                            "    print(y.n)\n"
                                            "}\n"},
                                   {.path = "z",
                                    .text = "pub struct S {\n"
                                            "    pub n: u8,\n"
                                            "    pub fn make() -> S {\n"
                                            "        return self\n"
                                            "    }\n"
                                            "}\n"
                                            "pub const b = S { n: 1 }\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(owner_of(checked, "n", 0, "a"), "S");
    EXPECT_EQ(owner_of(checked, "n", 1, "a"), "S");
}

TEST(NamesDeclaredTypes, AnnotatedConstantSeesALaterConstantWithoutAnnotation) {
    const Checked checked = check_one("struct S {\n"
                                      "    n: u8,\n"
                                      "}\n"
                                      "const a: u8 = b.n\n"
                                      "const b = S { n: 1 }\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "n", 1)).kind, SymbolKind::field);
}

TEST(NamesDeclaredTypes, PrivateFieldThroughSelfInAnotherModuleIsNx0302) {
    const Checked checked = check({{.path = "m",
                                    .text = "import s.{S, I}\n"
                                            "\n"
                                            "impl I for S {\n"
                                            "    pub fn f() -> u8 {\n"
                                            "        return self.n\n"
                                            "    }\n"
                                            "}\n"},
                                   {.path = "s",
                                    .text = "pub struct S {\n"
                                            "    n: u8,\n"
                                            "}\n"
                                            "pub interface I {\n"
                                            "    fn f() -> u8\n"
                                            "}\n"}});
    EXPECT_EQ(reported(checked), Diagnostics{private_item(5, "m")});
}

// ----- A generic impl keeps the base declaration of its self -----

namespace {

// Module "a" declares the generic struct and its interface; module "b" holds the impl, which is in
// another file, so a private field is not visible there. `body` is the text of the method body,
// which starts on line 7 of "b".
[[nodiscard]] Checked generic_impl(std::string_view target, std::string_view body) {
    return check({{.path = "a",
                   .text = "pub struct Box<T> {\n"
                           "    n: u8,\n"
                           "    pub p: u8,\n"
                           "    pub value: T,\n"
                           "}\n"
                           "pub type Small = Box<u8>\n"},
                  {.path = "b",
                   .text = "import a.{Box, Small}\n"
                           "interface I {\n"
                           "    fn get() -> u8\n"
                           "}\n"
                           "impl I for " +
                           std::string{target} +
                           " {\n"
                           "    pub fn get() -> u8 {\n" +
                           std::string{body} +
                           "    }\n"
                           "}\n"}});
}

// The line of the primary location of the only diagnostic's related location, in module "a".
[[nodiscard]] std::uint64_t related_line(const Checked& checked) {
    if (checked.resolution.diagnostics.size() != 1U ||
        checked.resolution.diagnostics.front().related.size() != 1U) {
        ADD_FAILURE() << "expected one diagnostic with one related location";
        return 0;
    }
    const nex::Span span = checked.resolution.diagnostics.front().related.front().span;
    return checked.map.locate(span.file, span.begin).value_or(nex::LineColumn{}).line;
}

}  // namespace

TEST(NamesDeclaredTypes, PrivateFieldThroughSelfOfAGenericImplIsNx0302) {
    const Checked checked = generic_impl("Box<u8>", "        return self.n\n");
    EXPECT_EQ(reported(checked), Diagnostics{private_item(7, "b")});
    EXPECT_EQ(related_line(checked), 2U);
    const nex::names::NameUse use = use_of(checked, "b", "n");
    EXPECT_TRUE(std::holds_alternative<nex::names::Failed>(use.outcome));
}

TEST(NamesDeclaredTypes, PrivateFieldByBareNameOfAGenericImplIsTheSame) {
    const Checked checked = generic_impl("Box<u8>", "        return n\n");
    EXPECT_EQ(reported(checked), Diagnostics{private_item(7, "b")});
    EXPECT_EQ(related_line(checked), 2U);
    EXPECT_TRUE(std::holds_alternative<nex::names::Failed>(use_of(checked, "b", "n").outcome));
}

TEST(NamesDeclaredTypes, PublicFieldOfAGenericImplResolvesBothWays) {
    const Checked checked = generic_impl("Box<u8>", "        return self.p + p\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    for (const std::size_t occurrence : {std::size_t{0}, std::size_t{1}}) {
        const Symbol& field = resolved(checked, use_of(checked, "b", "p", occurrence));
        EXPECT_EQ(field.kind, SymbolKind::field);
        EXPECT_EQ(nex::names::symbol(checked.resolution, field.parent.value()).name, "Box");
    }
}

TEST(NamesDeclaredTypes, UnknownMemberThroughSelfOfAGenericImplIsNx0301) {
    const Checked checked = generic_impl("Box<u8>", "        return self.typox\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved(7, "b")});
    EXPECT_TRUE(std::holds_alternative<nex::names::Failed>(use_of(checked, "b", "typox").outcome));
    // The bare spelling already said so.
    EXPECT_EQ(reported(generic_impl("Box<u8>", "        return typox\n")),
              Diagnostics{unresolved(7, "b")});
}

TEST(NamesDeclaredTypes, FieldOfGenericTypeThroughSelfOfAGenericImplIsDeferred) {
    const Checked checked = generic_impl("Box<u8>", "        return self.value.anything\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "b", "value")).kind, SymbolKind::field);
    EXPECT_EQ(deferred_reason(checked, "b", "anything"), DeferReason::generic_type);
}

TEST(NamesDeclaredTypes, MemberOnlyAGenericImplSuppliesIsDeferredThroughSelf) {
    const Checked checked = generic_impl("Box<u8>", "        return self.get() + self.nothing\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved(7, "b")});
    EXPECT_EQ(deferred_reason(checked, "b", "get", 2), DeferReason::generic_type);
    EXPECT_TRUE(
        std::holds_alternative<nex::names::Failed>(use_of(checked, "b", "nothing").outcome));
}

TEST(NamesDeclaredTypes, GenericTargetThroughAnAliasKeepsItsBase) {
    const Checked missing = generic_impl("Small", "        return self.n + self.typox\n");
    EXPECT_EQ(reported(missing), (Diagnostics{private_item(7, "b"), unresolved(7, "b")}));
    EXPECT_TRUE(std::holds_alternative<nex::names::Failed>(use_of(missing, "b", "n").outcome));
    EXPECT_TRUE(std::holds_alternative<nex::names::Failed>(use_of(missing, "b", "typox").outcome));
    const Checked fine = generic_impl("Small", "        return self.p\n");
    EXPECT_EQ(reported(fine), Diagnostics{});
    EXPECT_EQ(resolved(fine, use_of(fine, "b", "p")).kind, SymbolKind::field);
}

TEST(NamesDeclaredTypes, UnresolvedTargetOfAnImplKeepsItsDeferral) {
    const Checked checked = check_one("interface I {\n"
                                      "    fn get() -> u8\n"
                                      "}\n"
                                      "impl I for Missing<u8> {\n"
                                      "    fn get() -> u8 {\n"
                                      "        return self.n\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved(4)});
    EXPECT_EQ(deferred_reason(checked, "main", "n"), DeferReason::unknown_receiver);
}

TEST(NamesDeclaredTypes, UnknownMemberInASignatureLengthRejectsTheSignature) {
    const Checked checked = check_one("fn f(a: [u8; usize(1).oops]) {\n    nope()\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved(1)});
    EXPECT_TRUE(checked.resolution.signatures_rejected);
}

TEST(NamesDeclaredTypes, TestContextMemberResolves) {
    const Checked checked = check_one("test \"a\" {\n    expect.error(1)\n}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(resolved(checked, use_of(checked, "main", "error")).kind, SymbolKind::method);
}
