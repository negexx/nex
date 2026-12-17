// Generic parameters in bodies (slice 4 spec, Name lookup, Deferred lookups): a name that only a
// generic parameter declares is deferred as generic_type, whatever else the resolver has declared
// by then. The first tests grow the symbols of the package between two uses of one generic name,
// which once left a view of the name dangling.
#include "names/name_codes.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using names_fixture::check;
using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::deferred_reason;
using names_fixture::Module;
using names_fixture::Reported;
using names_fixture::reported;
using nex::names::DeferReason;
using Diagnostics = std::vector<Reported>;

constexpr std::string_view kMake{"interface Make {\n    static fn make()\n}\n"};

// Names around the size of the small-string buffer of the standard libraries (15 characters fit
// in MSVC and libstdc++, 22 in libc++), and one that is always on the heap.
constexpr std::array<std::string_view, 6> kGenericNames{
    "T",
    "Elem",
    "FifteenChars_ab",
    "SixteenChars_abc",
    "TwentyThreeChars_abcdef",
    "AVeryLongGenericParameterNameThatNoSmallStringBufferHolds",
};

[[nodiscard]] Reported unresolved(std::string module, std::uint64_t line) {
    return Reported{
        .code = nex::names::kUnresolvedName.text(), .module = std::move(module), .line = line};
}

// "fn f<name: Make>(p0: name, ...) { name.make(), locals, name.make() }": the uses are the first
// and the second one after `parameters` parameters and `locals` locals.
[[nodiscard]] std::string function_text(std::string_view name, std::size_t parameters,
                                        std::size_t locals) {
    std::string text{kMake};
    text += std::format("fn f<{}: Make>(", name);
    for (std::size_t index = 0; index < parameters; ++index) {
        text += std::format("{}p{}: {}", index == 0 ? "" : ", ", index, name);
    }
    text += std::format(") {{\n    {}.make()\n", name);
    for (std::size_t index = 0; index < locals; ++index) {
        text += std::format("    let l{} = 1\n", index);
    }
    text += std::format("    {}.make()\n}}\n", name);
    return text;
}

// Both uses of the name and both members have the outcome that a generic parameter gives them.
void expect_deferred_uses(const Checked& checked, std::string_view name, std::size_t parameters,
                          const std::string& label) {
    // The declaration, the parameters, then the two uses in the body.
    const std::size_t first = parameters + 1;
    EXPECT_EQ(deferred_reason(checked, "main", name, first), DeferReason::generic_type) << label;
    EXPECT_EQ(deferred_reason(checked, "main", name, first + 1), DeferReason::generic_type)
        << label;
    // `make` of the interface comes first.
    EXPECT_EQ(deferred_reason(checked, "main", "make", 1), DeferReason::unknown_receiver) << label;
    EXPECT_EQ(deferred_reason(checked, "main", "make", 2), DeferReason::unknown_receiver) << label;
}

}  // namespace

// The program of the review: three parameters and one local made the second use NX0301.
TEST(NamesGenerics, SecondUseAfterThreeParametersAndALocal) {
    const Checked checked = check_one("interface Make { static fn make() }\n"
                                      "fn f<T: Make>(x: T, y: T, z: T) {\n"
                                      "    T.make()\n"
                                      "    let a = 1\n"
                                      "    T.make()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "T", 4), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "T", 5), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "make", 1), DeferReason::unknown_receiver);
    EXPECT_EQ(deferred_reason(checked, "main", "make", 2), DeferReason::unknown_receiver);
}

// The second program of the review: the fourth local made the second use NX0301.
TEST(NamesGenerics, SecondUseAfterFourLocals) {
    const Checked checked = check_one("interface Make { static fn make() }\n"
                                      "fn f<T: Make>() {\n"
                                      "    T.make()\n"
                                      "    let a0 = 1\n"
                                      "    let a1 = 1\n"
                                      "    let a2 = 1\n"
                                      "    let a3 = 1\n"
                                      "    T.make()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{});
    EXPECT_EQ(deferred_reason(checked, "main", "T", 1), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "T", 2), DeferReason::generic_type);
    EXPECT_EQ(deferred_reason(checked, "main", "make", 1), DeferReason::unknown_receiver);
    EXPECT_EQ(deferred_reason(checked, "main", "make", 2), DeferReason::unknown_receiver);
}

TEST(NamesGenerics, OutcomeDoesNotDependOnTheNumberOfSymbols) {
    for (const std::string_view name : kGenericNames) {
        for (const std::size_t parameters : {0U, 1U, 2U, 3U, 4U, 7U}) {
            for (const std::size_t locals : {0U, 1U, 2U, 3U, 4U, 5U, 9U, 17U, 40U}) {
                const std::string label =
                    std::format("{} with {} parameters, {} locals", name, parameters, locals);
                const Checked checked = check_one(function_text(name, parameters, locals));
                EXPECT_EQ(reported(checked), Diagnostics{}) << label;
                expect_deferred_uses(checked, name, parameters, label);
            }
        }
    }
}

TEST(NamesGenerics, UnrelatedDeclarationsDoNotChangeTheOutcome) {
    for (const std::string_view name : kGenericNames) {
        for (const std::size_t unrelated : {0U, 1U, 2U, 3U, 5U, 8U, 30U}) {
            std::string before;
            std::string after;
            for (std::size_t index = 0; index < unrelated; ++index) {
                before += std::format("fn before{}() {{ }}\n", index);
                after += std::format("fn after{}() {{ }}\n", index);
            }
            const std::string label =
                std::format("{} with {} unrelated functions", name, unrelated);
            const Checked checked =
                check({Module{.path = "main", .text = before + function_text(name, 1, 2) + after}});
            EXPECT_EQ(reported(checked), Diagnostics{}) << label;
            EXPECT_EQ(deferred_reason(checked, "main", name, 2), DeferReason::generic_type)
                << label;
            EXPECT_EQ(deferred_reason(checked, "main", name, 3), DeferReason::generic_type)
                << label;
        }
    }
}

TEST(NamesGenerics, UnrelatedModulesDoNotChangeTheOutcome) {
    for (const std::size_t modules : {0U, 1U, 2U, 3U, 6U}) {
        std::vector<Module> package;
        for (std::size_t index = 0; index < modules; ++index) {
            package.push_back(
                Module{.path = std::format("a{}", index), .text = "fn one() { }\nfn two() { }\n"});
        }
        package.push_back(Module{.path = "main", .text = function_text("T", 2, 4)});
        for (std::size_t index = 0; index < modules; ++index) {
            package.push_back(Module{.path = std::format("z{}", index),
                                     .text = "struct S { n: u8 }\nfn one() { }\nfn two() { }\n"});
        }
        const Checked checked = check(std::move(package));
        const std::string label = std::format("{} unrelated modules on each side", modules);
        EXPECT_EQ(reported(checked), Diagnostics{}) << label;
        expect_deferred_uses(checked, "T", 2, label);
    }
}

// A parameter of the enclosing struct is in scope in each of its methods, and a method may add its
// own.
TEST(NamesGenerics, GenericsOfTheEnclosingStructInsideMethods) {
    for (const std::string_view name : kGenericNames) {
        for (const std::size_t locals : {0U, 1U, 2U, 3U, 4U, 6U, 11U, 25U}) {
            std::string body;
            for (std::size_t index = 0; index < locals; ++index) {
                body += std::format("        let l{} = 1\n", index);
            }
            const std::string text =
                std::string{kMake} + std::format("struct Box<{0}: Make> {{\n"
                                                 "    fn m<U: Make>(a: {0}, b: U) {{\n"
                                                 "        {0}.make()\n"
                                                 "        U.make()\n"
                                                 "{1}"
                                                 "        {0}.make()\n"
                                                 "        U.make()\n"
                                                 "    }}\n"
                                                 "    fn n() {{\n"
                                                 "        {0}.make()\n"
                                                 "{1}"
                                                 "        {0}.make()\n"
                                                 "    }}\n"
                                                 "}}\n",
                                                 name, body);
            const Checked checked = check_one(text);
            const std::string label = std::format("{} with {} locals", name, locals);
            EXPECT_EQ(reported(checked), Diagnostics{}) << label;
            // The declaration, the parameter a, then four uses in m and two in n.
            for (const std::size_t use : {2U, 3U, 4U, 5U}) {
                EXPECT_EQ(deferred_reason(checked, "main", name, use), DeferReason::generic_type)
                    << label << " use " << use;
            }
            for (const std::size_t use : {2U, 3U}) {
                EXPECT_EQ(deferred_reason(checked, "main", "U", use), DeferReason::generic_type)
                    << label << " use " << use;
            }
            for (const std::size_t use : {1U, 2U, 3U, 4U, 5U, 6U}) {
                EXPECT_EQ(deferred_reason(checked, "main", "make", use),
                          DeferReason::unknown_receiver)
                    << label << " member " << use;
            }
        }
    }
}

// The name of a generic parameter of another declaration, a spelling that differs from one in a
// character, and a name that nothing declares are still NX0301, after as many symbols as before.
TEST(NamesGenerics, UndeclaredNamesAreStillReported) {
    for (const std::size_t locals : {0U, 1U, 4U, 12U}) {
        std::string body;
        for (std::size_t index = 0; index < locals; ++index) {
            body += std::format("    let l{} = 1\n", index);
        }
        const std::string text = std::string{kMake} + "fn g<U: Make>() { }\n" +
                                 "fn f<T: Make>(x: T, y: T, z: T) {\n" + "    T.make()\n" + body +
                                 "    U.make()\n"        // another declaration's parameter
                                 "    TT.make()\n"       // longer than T
                                 "    Nothing.make()\n"  // not declared at all
                                 "    T.make()\n"
                                 "}\n";
        const Checked checked = check_one(text);
        const std::uint64_t first = 7 + locals;  // the line of `U.make()`
        const std::string label = std::format("{} locals", locals);
        EXPECT_EQ(reported(checked),
                  (Diagnostics{unresolved("main", first), unresolved("main", first + 1),
                               unresolved("main", first + 2)}))
            << label;
        EXPECT_EQ(deferred_reason(checked, "main", "T", 4), DeferReason::generic_type) << label;
        EXPECT_EQ(deferred_reason(checked, "main", "T", 5), DeferReason::generic_type) << label;
    }
}
