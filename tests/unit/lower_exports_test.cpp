// The @export(C) functions of a lowering for nex build (ADR 0035): what is recorded for C, its C
// signature, and each rejection with its code and place.
#include "ir/c_signature.hpp"
#include "ir/ir.hpp"
#include "lower/lower.hpp"
#include "lower_fixture.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"

#include <gtest/gtest.h>

#include <expected>
#include <format>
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
using nex::ir::CParameterKind;
using nex::ir::TypeKind;
using Strings = std::vector<std::string>;

constexpr std::string_view kLimit{
    " is not lowered yet: a limit of this compiler, not a rule of the language"};

[[nodiscard]] Made built(std::string text) {
    return made({{.path = "lib", .text = std::move(text)}}, {.for_build = true});
}

[[nodiscard]] std::string limit(std::string_view source, std::string_view what) {
    return std::format("NX1001 '{}': {}{}", source, what, kLimit);
}

[[nodiscard]] std::string invalid(std::string_view source, std::string_view message) {
    return std::format("NX1004 '{}': {}", source, message);
}

[[nodiscard]] std::string_view word(TypeKind kind) {
    switch (kind) {
        case TypeKind::void_type:
            return "void";
        case TypeKind::u8:
            return "u8";
        case TypeKind::i8:
            return "i8";
        case TypeKind::i32:
            return "i32";
        case TypeKind::u64:
            return "u64";
        case TypeKind::usize:
            return "usize";
        default:
            return "?";
    }
}

[[nodiscard]] std::string_view word(CParameterKind kind) {
    switch (kind) {
        case CParameterKind::value:
            return "";
        case CParameterKind::view_data:
            return "data ";
        case CParameterKind::view_length:
            return "length ";
        case CParameterKind::out:
            return "out ";
    }
    std::unreachable();
}

// Such as "i32 size(data u8 input #0, length usize input_len #0, out usize out) 1=bad invalid=2",
// where #0 is the parameter of the function.
[[nodiscard]] std::string signature_text(const nex::ir::Module& module,
                                         const nex::ir::Export& exported) {
    const std::expected<nex::ir::CSignature, std::string> made = c_signature(module, exported);
    if (!made) {
        return "none: " + made.error();
    }
    std::string parameters;
    for (const nex::ir::CParameter& one : made->parameters) {
        parameters += std::format("{}{}{} {}", parameters.empty() ? "" : ", ", word(one.kind),
                                  word(one.type), one.name);
        if (one.source) {
            parameters += std::format(" #{}", *one.source);
        }
    }
    std::string text = std::format("{} {}({})", word(made->result), made->name, parameters);
    if (made->statuses) {
        for (const nex::ir::CError& error : made->statuses->errors) {
            text += std::format(" {}={}", error.status, error.name);
        }
        text += std::format(" invalid={}", made->statuses->invalid_argument);
    }
    return text;
}

// The signature of each export that is recorded, after the function that it is.
[[nodiscard]] Strings exports_of(const Made& made) {
    Strings all;
    const nex::ir::Module& module = made.lowered.module;
    for (const nex::ir::Export& one : module.exports) {
        all.push_back(std::format("{}: {}", module.functions.at(one.function.index).name,
                                  signature_text(module, one)));
    }
    return all;
}

void expect_exported(const std::string& source, const std::string& signature) {
    SCOPED_TRACE(source);
    const Made made = built(source);
    EXPECT_EQ(exports_of(made), Strings{signature});
    EXPECT_EQ(reports(made), Strings{});
}

void expect_rejected(const std::string& source, const Strings& expected) {
    SCOPED_TRACE(source);
    const Made made = built(source);
    EXPECT_EQ(reports(made), expected);
    EXPECT_EQ(exports_of(made), Strings{});
}

// ----- What C sees -----

TEST(LowerExports, APlainFunctionHasThePlainSignature) {
    expect_exported("@export(C)\npub fn add(a: u8, b: i32) -> u64 { return 1 }\n",
                    "lib.add: u64 add(u8 a #0, i32 b #1)");
    expect_exported("@export(C)\npub fn nothing() {}\n", "lib.nothing: void nothing()");
    expect_exported("@export(C)\npub fn nothing() -> void {}\n", "lib.nothing: void nothing()");
    expect_exported("type Size = usize\n@export(C)\npub fn size(x: Size) -> Size { return x }\n",
                    "lib.size: usize size(usize x #0)");
}

TEST(LowerExports, AFunctionThatThrowsGivesAStatus) {
    const std::string errors = "pub enum E { truncated, bad }\n";
    expect_exported(errors + "@export(C)\npub fn size(input: View<u8>) -> usize throws(E) {\n"
                             "    if input.len == 0 { throw E.bad }\n    return input.len\n}\n",
                    "lib.size: i32 size(data u8 input #0, length usize input_len #0, out usize "
                    "out) 1=truncated 2=bad invalid=3");
    // No value, and so no out.
    expect_exported(errors + "@export(C)\npub fn check(x: i8, v: View<u8>) throws(E) {\n"
                             "    throw E.bad\n}\n",
                    "lib.check: i32 check(i8 x #0, data u8 v #1, length usize v_len #1) "
                    "1=truncated 2=bad invalid=3");
    // An alias of the error, and an integer that is taken.
    expect_exported(errors + "type Fault = E\n@export(C)\npub fn one(take x: u8) -> u8 "
                             "throws(Fault) { return x }\n",
                    "lib.one: i32 one(u8 x #0, out u8 out) 1=truncated 2=bad invalid=3");
}

TEST(LowerExports, AnErrorOfAnotherModule) {
    const Made made =
        lower_fixture::made({{.path = "errors", .text = "pub enum E { truncated, bad }\n"},
                             {.path = "lib",
                              .text = "import errors.{E}\n@export(C)\n"
                                      "pub fn check(x: u8) throws(E) { throw E.bad }\n"}},
                            {.for_build = true});
    EXPECT_EQ(exports_of(made),
              Strings{"lib.check: i32 check(u8 x #0) 1=truncated 2=bad invalid=3"});
    EXPECT_EQ(reports(made), Strings{});
}

// `take` of a view is NX0208 before this.
TEST(LowerExports, AViewWithAWrittenMode) {
    expect_exported("pub enum E { bad }\n@export(C)\n"
                    "pub fn size(read v: View<u8>) -> usize throws(E) { return v.len }\n",
                    "lib.size: i32 size(data u8 v #0, length usize v_len #0, out usize out) "
                    "1=bad invalid=2");
}

TEST(LowerExports, AParameterNameThatCannotBeUsedIsReplaced) {
    // A keyword of C, one of C++, a name of a standard header and one with an underscore first.
    expect_exported("@export(C)\npub fn f(int: u8, x: u8, class: u8, size_t: u8, _a: u8) {}\n",
                    "lib.f: void f(u8 arg0 #0, u8 x #1, u8 arg2 #2, u8 arg3 #3, u8 arg4 #4)");
    const std::string errors = "pub enum E { bad }\n";
    // out is the last parameter, where there is one.
    expect_exported(errors + "@export(C)\npub fn f(out: u8) -> u8 throws(E) { return out }\n",
                    "lib.f: i32 f(u8 arg0 #0, out u8 out) 1=bad invalid=2");
    expect_exported(errors + "@export(C)\npub fn f(out: u8) throws(E) {}\n",
                    "lib.f: i32 f(u8 out #0) 1=bad invalid=2");
    // The length of a view against a parameter of that name, before and after it.
    expect_exported(errors + "@export(C)\npub fn f(v: View<u8>, v_len: u8) throws(E) {}\n",
                    "lib.f: i32 f(data u8 v #0, length usize v_len #0, u8 arg1 #1) "
                    "1=bad invalid=2");
    expect_exported(errors + "@export(C)\npub fn f(v_len: u8, v: View<u8>) throws(E) {}\n",
                    "lib.f: i32 f(u8 v_len #0, data u8 arg1 #1, length usize arg1_len #1) "
                    "1=bad invalid=2");
    // A name that is written as argN stays with the parameter that has it.
    expect_exported("@export(C)\npub fn f(int: u8, arg0: u8) {}\n",
                    "lib.f: void f(u8 arg1 #0, u8 arg0 #1)");
    expect_exported(errors + "@export(C)\npub fn f(int: View<u8>, arg0_len: u8) throws(E) {}\n",
                    "lib.f: i32 f(data u8 arg1 #0, length usize arg1_len #0, u8 arg0_len #1) "
                    "1=bad invalid=2");
}

TEST(LowerExports, EachExportIsRecordedInOrder) {
    const Made made =
        lower_fixture::made({{.path = "a",
                              .text = "@export(C)\npub fn second() {}\nfn other() {}\n"
                                      "@export(C)\npub fn first() {}\n"},
                             {.path = "b", .text = "@export(C)\npub fn third() {}\n"}},
                            {.for_build = true});
    EXPECT_EQ(exports_of(made), (Strings{"a.second: void second()", "a.first: void first()",
                                         "b.third: void third()"}));
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_TRUE(nex::ir::print(made.lowered.module)
                    .starts_with("export second = a.second\nexport first = a.first\n"
                                 "export third = b.third\nfn a.second("));
}

TEST(LowerExports, OnlyABuildLooksForExports) {
    const std::string source = "@export(C, C)\nfn f(x: str) {}\n@export(C)\npub fn g() {}\n";
    const Made made = made_one(source);
    EXPECT_EQ(reports(made), Strings{});
    EXPECT_EQ(exports_of(made), Strings{});
    EXPECT_FALSE(nex::ir::print(made.lowered.module).contains("export"));
}

// ----- The rules of the attribute -----

TEST(LowerExports, OnlyATopLevelFunctionIsExported) {
    const std::string rule = "only a top-level function can be exported";
    expect_rejected("pub struct S {\n    @export(C)\n    pub a: u8\n    @export(C)\n"
                    "    pub fn f() {}\n}\n",
                    {invalid("@export(C)", rule), invalid("@export(C)", rule)});
    expect_rejected("@export(C)\npub enum E { bad }\n", {invalid("@export(C)", rule)});
    expect_rejected("@export(C)\npub const K: u8 = 1\n", {invalid("@export(C)", rule)});
    expect_rejected("@export(C)\ntest \"t\" {}\n", {invalid("@export(C)", rule)});
}

TEST(LowerExports, TheArgumentIsC) {
    for (const std::string_view mark : {"@export", "@export()", "@export(D)", "@export(C, C)",
                                        "@export(\"C\")", "@export(C.D)"}) {
        expect_rejected(std::format("{}\npub fn f() {{}}\n", mark),
                        {invalid(mark, "`@export` takes the one argument `C`: `@export(C)`")});
    }
}

// The place that a diagnostic names besides its own.
void expect_names_the_first(const nex::Diagnostic& diagnostic, const Made& made,
                            std::string_view source, std::string_view message) {
    ASSERT_EQ(diagnostic.related.size(), 1U);
    EXPECT_EQ(source_of(made, diagnostic.related.front().span), source);
    EXPECT_EQ(diagnostic.related.front().message, message);
}

TEST(LowerExports, ARepeatIsRejected) {
    const Made made = built("@export(C)\n@export(C,)\npub fn f() {}\n");
    ASSERT_EQ(reports(made),
              Strings{invalid("@export(C,)", "a function has one `@export`, and this is another")});
    expect_names_the_first(made.lowered.diagnostics.front(), made, "@export(C)",
                           "the first `@export` is here");
    EXPECT_EQ(exports_of(made), Strings{});
}

TEST(LowerExports, TheFunctionIsPubAndNotGeneric) {
    expect_rejected("@export(C)\nfn f() {}\n",
                    {invalid("f", "an exported function must be `pub`")});
    expect_rejected(
        "@export(C)\npub fn f<T>(x: T) {}\n",
        {invalid("f", "a generic function cannot be exported"), limit("f", "a generic function")});
}

TEST(LowerExports, ATypeThatCDoesNotHave) {
    const auto parameter = [](std::string_view type) {
        return invalid(type, std::format("a parameter of type {} has no C type, so the function "
                                         "cannot be exported",
                                         type));
    };
    for (const std::string_view type :
         {"void", "str", "String", "File", "Vec<u8>", "[u8; 4]", "Option<u8>", "S", "E"}) {
        expect_rejected(std::format("{}pub struct S {{ a: u8 }}\npub enum E {{ bad }}\n"
                                    "@export(C)\npub fn f(x: {}) {{}}\n",
                                    type == "File" ? "import std.fs.{File}\n" : "", type),
                        {parameter(type)});
    }
    expect_rejected("@export(C)\npub fn f(x: Allocator) {}\n", {parameter("Allocator")});
    expect_rejected("@export(C)\npub fn f() -> str { return \"a\" }\n",
                    {invalid("str", "a result of type str has no C type, so the function cannot be "
                                    "exported")});
    expect_rejected("pub enum E { bad }\n@export(C)\npub fn f() -> Option<u8> throws(E) {\n"
                    "    throw E.bad\n}\n",
                    {invalid("Option<u8>", "a result of type Option<u8> has no C type, so the "
                                           "function cannot be exported")});
    // Each is reported.
    expect_rejected("@export(C)\npub fn f(a: str, b: u8, c: void) {}\n",
                    {parameter("str"), parameter("void")});
}

TEST(LowerExports, AReservedName) {
    for (const std::string_view name : {"int",
                                        "class",
                                        "co_await",
                                        "_size",
                                        "__size",
                                        "nex_rt_size",
                                        "std",
                                        "errno",
                                        "errno_t",
                                        "wint_t",
                                        "wctype_t",
                                        "mbstate_t",
                                        "time_t",
                                        "va_list",
                                        "uint8_t",
                                        "size_t",
                                        "INT_FAST16_MAX",
                                        "ptrdiff_t",
                                        "main",
                                        "wmain",
                                        "WinMain",
                                        "wWinMain",
                                        "DllMain",
                                        "mainCRTStartup",
                                        "wmainCRTStartup",
                                        "WinMainCRTStartup",
                                        "wWinMainCRTStartup",
                                        "memcpy",
                                        "memmove",
                                        "memset",
                                        "memcmp",
                                        "malloc",
                                        "calloc",
                                        "realloc",
                                        "free",
                                        "exit",
                                        "abort"}) {
        const Made made = built(std::format("@export(C)\npub fn {}() {{}}\n", name));
        ASSERT_FALSE(reports(made).empty()) << name;
        EXPECT_EQ(reports(made).front(),
                  invalid(name, std::format("`{}` is a reserved name in C, so no function can be "
                                            "exported by it",
                                            name)));
        EXPECT_EQ(exports_of(made), Strings{}) << name;
    }
    // Names that only look like those.
    for (const std::string_view name : {"nex_size", "interest_t", "Main", "size_", "memory"}) {
        expect_exported(std::format("@export(C)\npub fn {}() {{}}\n", name),
                        std::format("lib.{0}: void {0}()", name));
    }
}

TEST(LowerExports, TwoExportsOfOneName) {
    const Made made = lower_fixture::made({{.path = "a", .text = "@export(C)\npub fn size() {}\n"},
                                           {.path = "b", .text = "@export(C)\npub fn size() {}\n"},
                                           {.path = "c", .text = "pub fn size() {}\n"}},
                                          {.for_build = true});
    EXPECT_EQ(exports_of(made), Strings{"a.size: void size()"});
    ASSERT_EQ(reports(made),
              (Strings{invalid("size", "a package exports one function as `size`, and "
                                       "this is another")}));
    const nex::Diagnostic& second = made.lowered.diagnostics.back();
    expect_names_the_first(second, made, "size", "the first `size` is here");
    EXPECT_EQ(second.related.front().span.file,
              made.typed.checked.package.modules.front().tree.file());
}

// ----- What is legal and not built yet -----

TEST(LowerExports, ATypeThatIsNotBuiltYet) {
    const std::string errors = "pub enum E { bad }\n";
    for (const std::string_view type : {"bool", "ViewMut<u8>", "View<u16>", "View<bool>"}) {
        expect_rejected(std::format("{}@export(C)\npub fn f({}x: {}) throws(E) {{}}\n", errors,
                                    type.starts_with("ViewMut") ? "edit " : "", type),
                        {limit(type, std::format("an export with a parameter of type {}", type))});
    }
    expect_rejected("@export(C)\npub fn f() -> bool { return true }\n",
                    {limit("bool", "an export with a result of type bool")});
    expect_rejected(errors + "@export(C)\npub fn f(x: View<u8>) -> View<u8> throws(E) { return x "
                             "}\n",
                    {limit("View<u8>", "an export with a result of type View<u8>")});
    expect_rejected(errors + "@export(C)\npub fn f() -> Result<u8, E> { return .ok(1) }\n",
                    {limit("Result<u8, E>", "an export with a result of type Result<u8, E>")});
    expect_rejected("@export(C)\npub fn f(edit x: u8) {}\n",
                    {limit("u8", "an export with an edit parameter")});
    // C has the type, and the body reports it too.
    const Strings found = reports(built("@export(C)\npub fn f(x: f64) {}\n"));
    ASSERT_FALSE(found.empty());
    EXPECT_EQ(found.front(), limit("f64", "an export with a parameter of type f64"));
}

// C has the layout of a @repr(C) type, wherever that is declared, and of no other.
TEST(LowerExports, ATypeWithTheLayoutOfC) {
    const std::string types = "@repr(C)\npub struct S { a: u8 }\n@repr(C)\npub enum E { bad }\n"
                              "@repr(D)\npub struct T { a: u8 }\n";
    expect_rejected(types + "@export(C)\npub fn f(s: S, e: E) -> S { return S { a: 1 } }\n",
                    {limit("S", "an export with a parameter of type S"),
                     limit("E", "an export with a parameter of type E"),
                     limit("S", "an export with a result of type S")});
    expect_rejected(types + "@export(C)\npub fn f(t: T) {}\n",
                    {invalid("T", "a parameter of type T has no C type, so the function cannot be "
                                  "exported")});
    const Made other = lower_fixture::made(
        {{.path = "lib", .text = "import types.{S}\n@export(C)\npub fn f(s: S) {}\n"},
         {.path = "types", .text = "@repr(C)\npub struct S { a: u8 }\n"}},
        {.for_build = true});
    EXPECT_EQ(reports(other), Strings{limit("S", "an export with a parameter of type S")});
}

TEST(LowerExports, AnErrorThatIsNotBuiltYet) {
    expect_rejected("pub enum E { bad(u8), worse }\n@export(C)\npub fn f() throws(E) {}\n",
                    {limit("E", "an export that throws E")});
    // The IR has no payload of void, but the enum has.
    expect_rejected("pub enum E { bad(void) }\n@export(C)\npub fn f() throws(E) {}\n",
                    {limit("E", "an export that throws E")});
    expect_rejected("import std.fs.{IoError}\n@export(C)\npub fn f() throws(IoError) {}\n",
                    {limit("IoError", "an export that throws IoError")});
    expect_rejected("@export(C)\npub fn f() throws(u8) {}\n",
                    {limit("u8", "an export that throws u8")});
}

// ADR 0044: a `from` case has a payload, so an export cannot throw its enum. A function that it
// calls can, and the export throws a case without one.
TEST(LowerExports, AnExportThrowsNoEnumWithAFromCase) {
    expect_rejected("pub enum F { x }\npub enum E { a(from F) }\n@export(C)\n"
                    "pub fn f() throws(E) {}\n",
                    {limit("E", "an export that throws E")});
}

TEST(LowerExports, AViewNeedsThrows) {
    expect_rejected("@export(C)\npub fn f(x: u8, a: View<u8>, b: View<u8>) {}\n",
                    {limit("View<u8>", "an export with a view and no `throws`")});
}

TEST(LowerExports, AnExportBesideMain) {
    const std::string source = "@export(C)\npub fn f() {}\nfn main() {}\n";
    const Made made = made_one(source, {.for_build = true});
    EXPECT_EQ(reports(made), Strings{limit("@export(C)", "an export in a package with `main`")});
    EXPECT_EQ(exports_of(made), Strings{});
    EXPECT_TRUE(made.lowered.module.entry.has_value());
}

// nex check reports the rules of the attribute as the build does, and nothing of what is only not
// built yet.
TEST(LowerExports, CheckReportsTheRulesThatTheBuildReports) {
    const Made made = built("pub struct S {\n    @export(C)\n    pub fn m() {}\n}\n"
                            "@export(D)\n@export(C)\nfn hidden(x: str) {}\n"
                            "@export(C)\npub fn later(x: bool) {}\n"
                            "@export(C)\npub fn fine() {}\n"
                            "fn main() {}\n");
    const auto& [checked, analysis] = made.typed;
    const auto found =
        nex::lower::check_exports(checked.map, checked.package, checked.resolution, analysis);
    ASSERT_TRUE(found.has_value()) << found.error();

    Strings of_check;
    for (const nex::Diagnostic& one : *found) {
        of_check.push_back(std::format("{} '{}': {}", one.code.text(),
                                       source_of(made, std::get<nex::Span>(one.primary)),
                                       one.message));
    }
    Strings of_build = reports(made);
    std::erase_if(of_build,
                  [](const std::string& report) { return !report.starts_with("NX1004"); });

    EXPECT_EQ(of_check.size(), 5U);
    EXPECT_EQ(of_check, of_build);
    EXPECT_GT(reports(made).size(), of_build.size());
}

}  // namespace
