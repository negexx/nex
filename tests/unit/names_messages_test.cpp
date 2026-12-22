// The messages of the name diagnostics that depend on what a name is (slice 4 corrective work).
#include "names/name_codes.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::Reported;
using names_fixture::reported;
using Diagnostics = std::vector<Reported>;

[[nodiscard]] Reported unresolved(std::string module, std::uint64_t line) {
    return Reported{
        .code = nex::names::kUnresolvedName.text(), .module = std::move(module), .line = line};
}

}  // namespace

namespace {

// The message of the only diagnostic.
[[nodiscard]] std::string only_message(const Checked& checked) {
    if (checked.resolution.diagnostics.size() != 1) {
        ADD_FAILURE() << "expected one diagnostic";
        return {};
    }
    return checked.resolution.diagnostics.front().message;
}

}  // namespace

TEST(NamesMessages, ATypeThatIsNotDeclaredSaysSo) {
    EXPECT_EQ(only_message(check_one("fn f(a: Nope) { }\n")), "`Nope` is not declared");
    EXPECT_EQ(only_message(check_one("fn f(a: u8) {\n    match a {\n"
                                     "        Nope.one => 1,\n        _ => 2,\n    }\n}\n")),
              "`Nope` is not declared");
    EXPECT_EQ(only_message(check_one("fn g() { }\nfn f(a: g) { }\n")), "`g` is not a type");
    EXPECT_EQ(only_message(check_one("fn g() { }\nfn f(a: u8) {\n    match a {\n"
                                     "        g.one => 1,\n        _ => 2,\n    }\n}\n")),
              "`g` is not a type");
}

// A visible value is declared, so in a type position it is a name of the wrong kind.
TEST(NamesMessages, AValueUsedAsATypeSaysItIsNotAType) {
    struct Use {
        std::string_view text;
        std::uint64_t line{};
    };

    constexpr std::array kUses{
        Use{.text = "fn f() {\n    let n = 1\n    let x: n = 2\n}\n", .line = 3},
        Use{.text = "fn f(n: u8) {\n    let x: n = 2\n}\n", .line = 2},
        Use{.text = "struct S {\n    n: u8,\n    fn f() {\n        let x: n = 2\n    }\n}\n",
            .line = 4},
        Use{.text =
                "fn f(n: u8) {\n    match n {\n        n.one => 1,\n        _ => 2,\n    }\n}\n",
            .line = 3},
        Use{.text = "fn f(n: u8) {\n    let x = n { }\n}\n", .line = 2},
        Use{.text = "fn f(n: u8) {\n    let x: View<n> = 2\n}\n", .line = 2},
        Use{.text = "fn f(n: u8) {\n    let x: n.other = 2\n}\n", .line = 2},
    };
    for (const auto& [text, line] : kUses) {
        const Checked checked = check_one(std::string{text});
        EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", line)}) << text;
        EXPECT_EQ(only_message(checked), "`n` is not a type") << text;
    }
}

// A local of another function or of a closed block is not visible, nor is a name in its own
// annotation, a field in a static fn or a parameter in a signature.
TEST(NamesMessages, AValueThatIsNotVisibleIsNotDeclared) {
    constexpr std::array<std::string_view, 5> kTexts{
        "fn g() {\n    let n = 1\n}\nfn f() {\n    let x: n = 2\n}\n",
        "fn f() {\n    {\n        let n = 1\n    }\n    let x: n = 2\n}\n",
        "fn f() {\n    let n: n = 1\n}\n",
        "struct S {\n    n: u8,\n    static fn f() {\n        let x: n = 2\n    }\n}\n",
        "fn f(n: u8, x: n) { }\n",
    };
    for (const std::string_view text : kTexts) {
        EXPECT_EQ(only_message(check_one(std::string{text})), "`n` is not declared") << text;
    }
}

// A name of the wrong kind is reported at each use and is no missing name.
TEST(NamesMessages, AValueUsedAsATypeDoesNotHideAMissingName) {
    const Checked checked = check_one("fn f(n: u8) {\n    let a: n = 1\n    let b: n = 2\n}\n"
                                      "fn g() {\n    n()\n}\n");
    EXPECT_EQ(reported(checked),
              (Diagnostics{unresolved("main", 2), unresolved("main", 3), unresolved("main", 6)}));
}

TEST(NamesMessages, ASecondMemberNamesItsType) {
    EXPECT_EQ(only_message(check_one("struct S {\n    a: u8,\n    a: u8,\n}\n")),
              "`a` is already a member of `S`");
    EXPECT_EQ(only_message(check_one("enum E {\n    a,\n    a,\n}\n")),
              "`a` is already a member of `E`");
    EXPECT_EQ(only_message(check_one("interface I {\n    fn f()\n    fn f()\n}\n")),
              "`f` is already a member of `I`");
    EXPECT_EQ(only_message(check_one("interface I {\n    fn len() -> usize\n}\n"
                                     "impl I for str {\n    fn len() -> usize {\n"
                                     "        return 1\n    }\n}\n")),
              "`len` is already a member of `str`");
    EXPECT_EQ(only_message(check_one("fn f(a: u8, a: u8) { }\n")),
              "`a` is already declared in this scope");
}
