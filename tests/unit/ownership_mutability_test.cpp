// Mutable places (NX0207): what may be assigned, passed for editing or viewed by a ViewMut
// (reference, Access modes and call sites, and Forming a ViewMut; ADR 0017; ADR 0019). Each
// expected place and text is written from them by hand.
#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/mutability.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis/ownership/walk.hpp"
#include "analysis_fixture.hpp"
#include "expect_same.hpp"
#include "flow_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ostream>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace ownership = nex::analysis::ownership;

// On lines of their own before each program.
constexpr std::string_view kHelpers{"struct Pair { first: Vec<u8>, total: usize }\n"
                                    "fn keep<T>(take value: T) { }\n"
                                    "fn peek(v: View<u8>) { }\n"
                                    "fn fill(edit w: ViewMut<u8>) { }\n"
                                    "fn reset(edit b: Vec<u8>) { }\n"
                                    "fn whole_mut(edit p: Vec<u8>) -> ViewMut<u8> => p\n"
                                    "fn fresh() -> Vec<u8> => fresh()\n"
                                    "fn pair() -> Pair => pair()\n"};

constexpr std::string_view kTemporary{"a temporary value or a constant cannot be changed"};
constexpr std::string_view kShared{"nothing can be changed through a `View` or a `str`"};
constexpr std::string_view kPart{
    "a part of a `ViewMut` can only be an `edit` argument, or be read, written or measured in place"};

[[nodiscard]] std::string fixed(std::string_view name) {
    return std::format("`{}` is not a `var` binding, so it cannot be changed", name);
}

[[nodiscard]] std::string read_only(std::string_view name) {
    return std::format("`{}` is a `read` parameter, so it cannot be changed", name);
}

[[nodiscard]] std::string lent(std::string_view name) {
    return std::format("`{}` is lent to this function, so it cannot be assigned", name);
}

struct Found {
    std::int64_t line{};
    std::string at;
    std::string code;
    std::string message;

    friend bool operator==(const Found&, const Found&) = default;

    friend std::ostream& operator<<(std::ostream& out, const Found& found) {
        std::print(out, R"({{{}, "{}", {}, "{}"}})", found.line, found.at, found.code,
                   found.message);
        return out;
    }
};

using Founds = std::vector<Found>;

[[nodiscard]] Found immutable(std::int64_t line, std::string_view at, std::string_view message) {
    return {.line = line, .at = std::string{at}, .code = "NX0207", .message = std::string{message}};
}

// What the checker says of the program, which must have no other error.
[[nodiscard]] Founds found_in(std::string_view program,
                              std::size_t limit = nex::kDefaultMaxDiagnostics) {
    const std::string text = std::format("{}{}", kHelpers, program);
    const analysis_fixture::Typed typed =
        analysis_fixture::type_check({{.path = "main", .text = text}});
    if (!typed.checked.resolution.diagnostics.empty() || !typed.analysis.diagnostics.empty()) {
        ADD_FAILURE() << "the program has another error\n" << program;
        for (const nex::Diagnostic& diagnostic : typed.analysis.diagnostics) {
            ADD_FAILURE() << diagnostic.code.text() << ": " << diagnostic.message;
        }
        return {};
    }
    const auto checked = ownership::check(typed.checked.map, typed.checked.package,
                                          typed.checked.resolution, typed.analysis, limit);
    if (!checked) {
        ADD_FAILURE() << checked.error() << "\n" << program;
        return {};
    }
    Founds founds;
    for (const nex::Diagnostic& diagnostic : *checked) {
        const nex::Span span = std::get<nex::Span>(diagnostic.primary);
        const auto at = typed.checked.map.locate(span.file, span.begin);
        founds.push_back({.line = static_cast<std::int64_t>(at.value_or(nex::LineColumn{}).line) -
                                  std::ranges::count(kHelpers, '\n'),
                          .at = text.substr(span.begin, span.end - span.begin),
                          .code = std::string{diagnostic.code.text()},
                          .message = diagnostic.message});
    }
    return founds;
}

struct Rejected {
    std::string_view text;
    Found found;
};

void expect_rejected(const std::vector<Rejected>& programs) {
    for (const auto& [text, found] : programs) {
        EXPECT_EQ(found_in(text), Founds{found}) << text;
    }
}

void expect_clean(const std::vector<std::string_view>& programs) {
    for (const std::string_view text : programs) {
        EXPECT_EQ(found_in(text), Founds{}) << text;
    }
}

// ----- Each kind of root -----

TEST(OwnershipMutability, OnlyAVarBindingIsAssignedOrEdited) {
    expect_rejected({
        {.text = "fn f() {\n    let n: usize = 0\n    n += 1\n}\n",
         .found = immutable(3, "n += 1", fixed("n"))},
        {.text = "fn f() {\n    let b = fresh()\n    reset(b)\n}\n",
         .found = immutable(3, "b", fixed("b"))},
        {.text = "fn f() {\n    let p = pair()\n    p.total = 1\n}\n",
         .found = immutable(3, "p.total = 1", fixed("p"))},
        {.text = "fn f() {\n    let b = fresh()\n    b[0] = 1\n}\n",
         .found = immutable(3, "b[0] = 1", fixed("b"))},
        {.text = "fn f() {\n    let b = fresh()\n    let w: ViewMut<u8> = b\n}\n",
         .found = immutable(3, "b", fixed("b"))},
        {.text = "fn f() {\n    let b = fresh()\n    fill(b[1..])\n}\n",
         .found = immutable(3, "b[1..]", fixed("b"))},
    });
    expect_clean({
        "fn f() {\n    var n: usize = 0\n    n += 1\n    n = 2\n}\n",
        "fn f() {\n    var b = fresh()\n    reset(b)\n    b[0] = 1\n    b[0] += 1\n"
        "    let w: ViewMut<u8> = b\n    fill(b[1..])\n}\n",
        "fn f() {\n    var p = pair()\n    p.total = 1\n    reset(p.first)\n}\n",
    });
}

TEST(OwnershipMutability, APatternALoopOrACatchBindingIsNotMutable) {
    expect_rejected({
        {.text = "fn f(o: Option<usize>) {\n    match o {\n        .some(n) => { n = 1 }\n"
                 "        .none => { }\n    }\n}\n",
         .found = immutable(3, "n = 1", fixed("n"))},
        {.text = "fn f() {\n    for i in 0..3 {\n        i = 1\n    }\n}\n",
         .found = immutable(3, "i = 1", fixed("i"))},
    });
    // The hidden counter of a loop is stored to, which is no write of the program.
    expect_clean({"fn f() {\n    for i in 0..3 {\n        keep(i)\n    }\n    for _ in 0..3 { }\n"
                  "}\n"});
}

TEST(OwnershipMutability, AParameterIsMutableWhenItIsEditOrTake) {
    expect_rejected({
        {.text = "fn f(n: usize) {\n    n = 1\n}\n",
         .found = immutable(2, "n = 1", read_only("n"))},
        {.text = "fn f(read b: Vec<u8>) {\n    reset(b)\n}\n",
         .found = immutable(2, "b", read_only("b"))},
        {.text = "fn f(b: Vec<u8>) {\n    b[0] = 1\n}\n",
         .found = immutable(2, "b[0] = 1", read_only("b"))},
    });
    expect_clean({
        "fn f(edit n: usize, take m: usize) {\n    n = 1\n    m = 1\n}\n",
        "fn f(edit b: Vec<u8>, take c: Vec<u8>) {\n    reset(b)\n    reset(c)\n"
        "    b[0] = 1\n    c[0] = 1\n}\n",
    });
}

TEST(OwnershipMutability, SelfIsMutableInAnEditOrATakeMethod) {
    expect_rejected({
        {.text = "struct C { n: usize\n    fn set() {\n        n = 1\n    }\n}\n",
         .found = immutable(3, "n = 1", read_only("self"))},
        {.text = "struct C { b: Vec<u8>\n    fn set() {\n        reset(self.b)\n    }\n}\n",
         .found = immutable(3, "self.b", read_only("self"))},
    });
    expect_clean({
        "struct C { n: usize, b: Vec<u8>\n    edit fn set() {\n        n = 1\n"
        "        reset(self.b)\n    }\n    take fn done() {\n        n = 1\n    }\n}\n",
    });
}

// ADR 0057 rows 9, 11 and 12: the block changes the parts of its self, and never the whole.
TEST(OwnershipMutability, ADropBlockChangesTheFieldsOfItsSelfAndNotTheWhole) {
    constexpr std::string_view kWhole{"`self` cannot be changed as a whole in its `drop` block"};
    const auto in_block = [](std::string_view statements) {
        return found_in(std::format("struct Own {{ log: Vec<u8>, slot: Option<Vec<u8>>, n: usize\n"
                                    "fn size() -> usize => n\n"
                                    "edit fn empty() {{ log.clear() }}\n"
                                    "drop {{\n{}\n}} }}\n"
                                    "fn see(own: Own) {{ }}\n"
                                    "fn change(edit own: Own) {{ }}\n"
                                    "fn make() -> Own => make()\n",
                                    statements));
    };
    for (const auto& [statement, at] : {
             std::pair{"change(self)", "self"},
             std::pair{"change(edit self)", "self"},
             std::pair{"self.empty()", "self"},
             std::pair{"_ = replace(edit self, make())", "self"},
         }) {
        EXPECT_EQ(in_block(statement), (Founds{immutable(5, at, kWhole)})) << statement;
    }
    for (
        const std::string_view statements : {
            "n = n + 1",
            "self.n = self.size()",
            "log.push(1) catch { }",
            "log = fresh()",
            "log[0] = 1",
            "reset(edit log)",
            "fill(self.log)",
            "_ = replace(edit slot, .none)",
            "match edit slot {\n .some(v) => reset(v)\n .none => { }\n}",
            "see(self)",
            // Another value of the same type is an ordinary one.
            "var other = make()\n change(other)\n other = make()\n other.empty()\n keep(take other)",
        }) {
        EXPECT_EQ(in_block(statements), Founds{}) << statements;
    }
}

// The syntax has no `self = v` (NX0102), so a store to the whole is made of one to a field.
TEST(OwnershipMutability, ADropBlockDoesNotAssignItsSelf) {
    namespace flow = nex::analysis::flow;
    const flow_fixture::Lowered made = flow_fixture::lowered(
        {{.path = "main", .text = "struct Own { n: usize, drop { n = 0 } }\n"}});
    ASSERT_EQ(made.graphs.graphs.size(), 1U);
    flow::Graph graph = made.graphs.graphs.front();
    const auto refused = [&made, &graph] {
        return ownership::detail::check_mutability(graph, made.typed.analysis,
                                                   ownership::detail::facts_of(graph));
    };
    EXPECT_TRUE(refused().empty());
    for (flow::Block& block : graph.blocks) {
        for (flow::Instruction& instruction : block.instructions) {
            if (auto* store = std::get_if<flow::Store>(&instruction.data)) {
                store->place.projections.clear();
            }
        }
    }
    const auto found = refused();
    ASSERT_EQ(found.size(), 1U);
    expect_same(found.front().code.text(), "NX0207");
    expect_same(found.front().message, "`self` cannot be changed as a whole in its `drop` block");
}

TEST(OwnershipMutability, ATemporaryOrAConstantIsNotMutable) {
    expect_rejected({
        {.text = "fn f() {\n    reset(fresh())\n}\n", .found = immutable(2, "fresh()", kTemporary)},
        {.text = "fn f() {\n    fresh().clear()\n}\n",
         .found = immutable(2, "fresh()", kTemporary)},
        {.text = "fn f() {\n    pair().total = 1\n}\n",
         .found = immutable(2, "pair().total = 1", kTemporary)},
        {.text = "fn f() {\n    let w: ViewMut<u8> = fresh()\n}\n",
         .found = immutable(2, "fresh()", kTemporary)},
        // Static data is read only.
        {.text = "const k: [u8; 2] = [1, 2]\nfn f() {\n    fill(k[..])\n}\n",
         .found = immutable(3, "k[..]", kTemporary)},
        {.text = "const k: [u8; 2] = [1, 2]\nfn f() {\n    k[0] = 1\n}\n",
         .found = immutable(3, "k[0] = 1", kTemporary)},
        {.text = "fn f() {\n    const k: [u8; 2] = [1, 2]\n    fill(k[..])\n}\n",
         .found = immutable(3, "k[..]", kTemporary)},
    });
}

// ----- A ViewMut -----

TEST(OwnershipMutability, AViewMutBindingThatHoldsItsOwnViewIsWritten) {
    // No ViewMut is formed of what is only read.
    expect_rejected({
        {.text = "fn f(a: Vec<u8>) {\n    fill(a)\n}\n",
         .found = immutable(2, "a", read_only("a"))},
        {.text = "fn f(a: Vec<u8>) {\n    fill(a[1..])\n}\n",
         .found = immutable(2, "a[1..]", read_only("a"))},
        {.text = "fn f(a: Vec<u8>) {\n    let w: ViewMut<u8> = a\n}\n",
         .found = immutable(2, "a", read_only("a"))},
    });
    expect_clean({
        "fn f(edit a: ViewMut<u8>, edit p: Vec<u8>) {\n    a[0] = 1\n    fill(a)\n"
        "    let w: ViewMut<u8> = p\n    w[0] = 1\n    fill(w)\n}\n",
        "fn f(edit a: ViewMut<u8>) -> usize {\n    keep(a[0])\n    return a.len\n}\n",
    });
}

TEST(OwnershipMutability, AnEditViewMutParameterIsNotAssigned) {
    expect_rejected({
        {.text = "fn f(edit dst: ViewMut<u8>, edit p: Vec<u8>) {\n"
                 "    let w: ViewMut<u8> = p\n    dst = w\n}\n",
         .found = immutable(3, "dst = w", lent("dst"))},
    });
    // The assignment and the move of what is assigned are two accesses.
    EXPECT_EQ(found_in("fn f(edit dst: ViewMut<u8>, edit other: ViewMut<u8>) {\n"
                       "    dst = other\n}\n"),
              (Founds{immutable(2, "dst = other", lent("dst")),
                      {.line = 2,
                       .at = "other",
                       .code = "NX0211",
                       .message = "`other` is lent to this function, so it cannot be moved"}}));
    expect_clean({"fn f(edit p: Vec<u8>, edit q: Vec<u8>) {\n"
                  "    let x: ViewMut<u8> = q\n    var w: ViewMut<u8> = p\n    w = x\n}\n"});
}

TEST(OwnershipMutability, ACallResultViewMutIsNotAMutablePlace) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    fill(whole_mut(p))\n}\n",
         .found = immutable(2, "whole_mut(p)", kTemporary)},
        {.text = "fn f(edit p: Vec<u8>) {\n    whole_mut(p)[0] = 1\n}\n",
         .found = immutable(2, "whole_mut(p)[0] = 1", kTemporary)},
    });
    expect_clean({"fn f(edit p: Vec<u8>) {\n    fill(whole_mut(p)[1..])\n"
                  "    keep(whole_mut(p)[0])\n}\n"});
}

TEST(OwnershipMutability, TheElementsOfAViewMutThatIsAnElementAreWritten) {
    expect_clean({"fn f(edit w: ViewMut<ViewMut<u8>>) {\n    w[0][0] = 1\n    fill(w[0])\n"
                  "    fill(w[0][1..])\n}\n"});
    // Not where it is reached through a View.
    expect_rejected({
        {.text = "fn f(w: View<ViewMut<u8>>) {\n    w[0][0] = 1\n}\n",
         .found = immutable(2, "w[0][0] = 1", kShared)},
        {.text = "fn f(w: View<ViewMut<u8>>) {\n    fill(w[0])\n}\n",
         .found = immutable(2, "w[0]", kShared)},
    });
}

// ----- A part of a ViewMut -----

TEST(OwnershipMutability, APartOfAViewMutIsUsedOnlyInPlaceOrForEditing) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<u8>) {\n    let x: ViewMut<u8> = w[1..]\n}\n",
         .found = immutable(2, "w[1..]", kPart)},
        {.text = "fn f(edit p: Vec<u8>) -> ViewMut<u8> {\n    let w: ViewMut<u8> = p\n"
                 "    return w[1..]\n}\n",
         .found = immutable(3, "w[1..]", kPart)},
        {.text = "fn f(edit w: ViewMut<u8>) {\n    _ = w[1..]\n}\n",
         .found = immutable(2, "w[1..]", kPart)},
        {.text = "fn f(edit w: ViewMut<u8>) {\n    fill(w[1..][1..])\n}\n",
         .found = immutable(2, "w[1..]", kPart)},
    });
    expect_clean({"fn f(edit w: ViewMut<u8>) -> usize {\n    fill(w[1..])\n    w[1..][0] = 1\n"
                  "    w[1..][0] += 1\n    keep(w[1..][0])\n    return w[1..].len\n}\n",
                  "fn f(edit p: Vec<u8>) {\n    let v: View<u8> = p[1..]\n    peek(p[1..])\n"
                  "}\n"});
}

// ----- What is shared -----

TEST(OwnershipMutability, NothingIsChangedThroughAViewOrAStr) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    var v: View<u8> = p\n    v[0] = 1\n}\n",
         .found = immutable(3, "v[0] = 1", kShared)},
        {.text = "fn f(edit p: Vec<u8>) {\n    var v: View<u8> = p\n"
                 "    let w: ViewMut<u8> = v\n}\n",
         .found = immutable(3, "v", kShared)},
        {.text = "fn f(edit p: Vec<u8>) {\n    var v: View<u8> = p\n    fill(v)\n}\n",
         .found = immutable(3, "v", kShared)},
        {.text = "fn f() {\n    var s: str = \"abc\"\n    fill(s[1..])\n}\n",
         .found = immutable(3, "s[1..]", kShared)},
        // A chain that crosses a View, whatever is below it.
        {.text = "fn f(edit p: Vec<u8>) {\n    var v: View<u8> = p\n    fill(v[1..][1..])\n}\n",
         .found = immutable(3, "v[1..][1..]", kShared)},
        // The type of a payload is that of the Option.
        {.text = "fn f(o: Option<View<u8>>) {\n    match o {\n        .some(v) => { fill(v) }\n"
                 "        .none => { }\n    }\n}\n",
         .found = immutable(3, "v", kShared)},
        {.text = "fn f(o: Option<View<u8>>) {\n    match o {\n        .some(v) => { v[0] = 1 }\n"
                 "        .none => { }\n    }\n}\n",
         .found = immutable(3, "v[0] = 1", kShared)},
    });
    // The view itself is rebound.
    expect_clean({"fn f(edit p: Vec<u8>) {\n    var v: View<u8> = p\n    v = p[1..]\n}\n"});
}

// An element that is a View or a str shares what it views, wherever the element itself is kept.
TEST(OwnershipMutability, NoViewMutIsFormedOfAnElementThatIsShared) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<View<u8>>) {\n    fill(w[0])\n}\n",
         .found = immutable(2, "w[0]", kShared)},
        {.text = "fn g(edit w: ViewMut<str>) {\n    let x: ViewMut<u8> = w[0]\n}\n",
         .found = immutable(2, "w[0]", kShared)},
        {.text = "fn f(w: View<View<u8>>) {\n    fill(w[0])\n}\n",
         .found = immutable(2, "w[0]", kShared)},
    });
    expect_clean({"fn h(edit w: ViewMut<ViewMut<u8>>) {\n    fill(w[0])\n}\n"});
}

// A range of an owner has the type of a View, so what is taken of it again is reached through one.
TEST(OwnershipMutability, OnlyOneRangeOfAnOwnerIsMutable) {
    expect_clean({"fn f(edit p: Vec<u8>) {\n    fill(p[1..])\n}\n"});
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    fill(p[1..][1..])\n}\n",
         .found = immutable(2, "p[1..][1..]", kShared)},
        {.text = "fn f(edit p: Vec<u8>) {\n    p[1..][0] = 1\n}\n",
         .found = immutable(2, "p[1..][0] = 1", kShared)},
    });
}

// The arms of a match pass the place through, and each forms the ViewMut that is passed.
TEST(OwnershipMutability, AMatchWhoseArmsFormAViewMutIsPassedForEditing) {
    expect_clean({
        "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<usize>) {\n"
        "    fill(match o { .some(_) => p, .none => q })\n}\n",
        "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<usize>) {\n"
        "    fill(match o { .some(_) => p[1..], .none => q })\n}\n",
        "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<usize>) {\n"
        "    fill(match o { .some(_) => p, .none => match o { .some(_) => q[1..], .none => q } })"
        "\n}\n",
    });
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<usize>) {\n"
                 "    fill(match o { .some(_) => p, .none => whole_mut(q) })\n}\n",
         .found = immutable(2, "match o { .some(_) => p, .none => whole_mut(q) }", kTemporary)},
        // An arm that is refused where it forms is reported there alone.
        {.text = "fn f(edit p: Vec<u8>, q: Vec<u8>, o: Option<usize>) {\n"
                 "    fill(match o { .some(_) => p, .none => q })\n}\n",
         .found = immutable(2, "q", read_only("q"))},
    });
}

// The success of a catch is what a call returned, whatever the fallback forms.
TEST(OwnershipMutability, ACatchThatPassesACallResultIsNotAMutablePlace) {
    expect_rejected({
        {.text = "enum E { bad }\n"
                 "fn part(edit p: Vec<u8>) -> ViewMut<u8> throws(E) { return p }\n"
                 "fn f(edit p: Vec<u8>, edit q: Vec<u8>) {\n"
                 "    fill(part(p) catch q)\n}\n",
         .found = immutable(4, "part(p) catch q", kTemporary)},
    });
}

TEST(OwnershipMutability, ACatchBindingIsNotMutable) {
    expect_rejected({
        {.text = "enum E { bad, worse }\n"
                 "fn number() -> usize throws(E) { return 1 }\n"
                 "fn f() {\n    let n = number() catch |e| {\n        e = E.worse\n"
                 "        return\n    }\n}\n",
         .found = immutable(5, "e = E.worse", fixed("e"))},
    });
}

TEST(OwnershipMutability, CodeThatIsNotReachedIsSilent) {
    expect_clean({"fn f(a: Vec<u8>) {\n    return\n    a[0] = 1\n    fill(a)\n}\n"});
}

// ----- Lent bindings (ADR 0056), written into a lowered graph -----

// What is refused in f, whose pattern binding a is lent.
[[nodiscard]] std::vector<std::string> refused_of_lent(std::string_view program,
                                                       nex::AccessMode mode) {
    const flow_fixture::Lowered made =
        flow_fixture::lowered({{.path = "main", .text = std::format("{}{}", kHelpers, program)}});
    const nex::analysis::flow::Graph graph = flow_fixture::lent(made, "f", {"a"}, mode);
    std::vector<std::string> refused;
    for (const ownership::detail::Violation& violation : ownership::detail::check_mutability(
             graph, made.typed.analysis, ownership::detail::facts_of(graph))) {
        refused.push_back(std::format("{} {}", violation.code.text(), violation.message));
    }
    return refused;
}

using Refused = std::vector<std::string>;

TEST(OwnershipMutability, ALentBindingIsMutableWhenItIsLentToEdit) {
    for (const std::string_view use :
         {"reset(a.first)", "a.first[0] = 1", "a.total = 1", "a = pair()", "fill(a.first[1..])"}) {
        // Neither that x is a take parameter nor that no var names the binding matters.
        const std::string program =
            std::format("fn f(take x: Option<Pair>) {{\n    match x {{\n        .some(a) => {{\n"
                        "            {}\n        }}\n        .none => {{}}\n    }}\n}}\n",
                        use);
        EXPECT_EQ(refused_of_lent(program, nex::AccessMode::edit), Refused{}) << use;
        EXPECT_EQ(refused_of_lent(program, nex::AccessMode::read),
                  Refused{"NX0207 `a` is lent by its pattern to be read, so it cannot be changed"})
            << use;
    }
}

// A ViewMut in it is as that of a parameter: written through where it is lent to edit, and never
// replaced, as what is matched would then hold a view that it was not given.
TEST(OwnershipMutability, AViewMutInALentBindingIsWrittenThroughAndNotReplaced) {
    const auto program = [](std::string_view use) {
        return std::format("fn maybe_mut(edit p: Vec<u8>) -> Option<ViewMut<u8>> => maybe_mut(p)\n"
                           "fn f(edit p: Vec<u8>, edit q: Vec<u8>) {{\n"
                           "    let w: ViewMut<u8> = q\n    var m = maybe_mut(p)\n    match m {{\n"
                           "        .some(a) => {{\n            {}\n        }}\n"
                           "        .none => {{}}\n    }}\n}}\n",
                           use);
    };
    for (const std::string_view use : {"a[0] = 1", "fill(a)"}) {
        EXPECT_EQ(refused_of_lent(program(use), nex::AccessMode::edit), Refused{}) << use;
        EXPECT_EQ(refused_of_lent(program(use), nex::AccessMode::read),
                  Refused{"NX0207 `a` is lent by its pattern to be read, so it cannot be changed"})
            << use;
    }
    EXPECT_EQ(
        refused_of_lent(program("a = w"), nex::AccessMode::edit),
        Refused{"NX0207 `a` is lent by its pattern and holds a view, so it cannot be assigned"});
}

// ----- match edit (ADR 0056, rows 2 and 5), from source -----

constexpr std::string_view kSlots{"enum Job { both(Vec<u8>, u8), idle }\n"
                                  "struct Cell { job: Job }\n"
                                  "struct Holder {\n    job: Job\n"
                                  "    edit fn reset() { match edit self.job { .both(a, _) => "
                                  "a.clear(), .idle => {} } }\n}\n"
                                  "fn job() -> Job => job()\n"
                                  "fn tried() -> Job throws(Bad) { throw .one }\n"
                                  "enum Bad { one }\n"
                                  "const fixed: Option<u8> = .some(1)\n"};

[[nodiscard]] Founds found_in_match(std::string_view parameters, std::string_view before,
                                    std::string_view match) {
    Founds founds =
        found_in(std::format("{}fn f({}) {{\n{}\n{}\n}}\n", kSlots, parameters, before, match));
    for (Found& found : founds) {
        found.line -= std::ranges::count(kSlots, '\n') + 1;
    }
    return founds;
}

// Whatever its arms bind, and if they bind nothing.
TEST(OwnershipMutability, AMatchEditTakesOnlyAMutablePlace) {
    struct Row {
        std::string_view parameters;
        std::string_view before;
        std::string_view scrutinee;
        std::string why;
    };

    const std::string of_a = "`a` is lent by its pattern to be read, so it cannot be changed";
    const std::array rows{
        Row{.parameters = "x: Job", .before = "", .scrutinee = "x", .why = read_only("x")},
        Row{.parameters = "", .before = "let x = job()", .scrutinee = "x", .why = fixed("x")},
        Row{.parameters = "c: Cell", .before = "", .scrutinee = "c.job", .why = read_only("c")},
        Row{.parameters = "v: Vec<Job>", .before = "", .scrutinee = "v[0]", .why = read_only("v")},
        Row{.parameters = "v: View<Job>",
            .before = "",
            .scrutinee = "v[0]",
            .why = std::string{kShared}},
        Row{.parameters = "edit p: Vec<Job>",
            .before = "let v: View<Job> = p",
            .scrutinee = "v[0]",
            .why = std::string{kShared}},
        Row{.parameters = "edit p: Vec<Job>",
            .before = "var v: View<Job> = p",
            .scrutinee = "v[0]",
            .why = std::string{kShared}},
        Row{.parameters = "", .before = "", .scrutinee = "job()", .why = std::string{kTemporary}},
        Row{.parameters = "",
            .before = "",
            .scrutinee = "tried() catch { return }",
            .why = std::string{kTemporary}},
    };
    for (const Row& row : rows) {
        for (const std::string_view arms : {".both(a, n) => {}, .idle => {}", "_ => {}",
                                            ".both(_, n) => {}, _ => {}", ".idle => {}, _ => {}"}) {
            SCOPED_TRACE(std::format("match edit {} {{ {} }}", row.scrutinee, arms));
            expect_same(found_in_match(row.parameters, row.before,
                                       std::format("match edit {} {{ {} }}", row.scrutinee, arms)),
                        Founds{immutable(2, row.scrutinee, row.why)});
        }
    }
    // A Copy value too, and a named constant.
    for (const std::string_view arms : {".some(n) => {}, .none => {}", "_ => {}"}) {
        expect_same(found_in_match("x: Option<u8>", "", std::format("match edit x {{ {} }}", arms)),
                    Founds{immutable(2, "x", read_only("x"))});
        expect_same(found_in_match("", "", std::format("match edit fixed {{ {} }}", arms)),
                    Founds{immutable(2, "fixed", kTemporary)});
    }
    // What another pattern lends to be read.
    expect_same(found_in_match("edit o: Option<Job>", "",
                               "match o { .some(a) => match edit a { _ => {} }, .none => {} }"),
                Founds{immutable(2, "a", of_a)});
}

TEST(OwnershipMutability, AMatchEditTakesEveryMutablePlace) {
    struct Row {
        std::string_view parameters;
        std::string_view before;
        std::string_view scrutinee;
    };

    for (const auto& [parameters, before, scrutinee] : {
             Row{.parameters = "edit x: Job", .before = "", .scrutinee = "x"},
             Row{.parameters = "take x: Job", .before = "", .scrutinee = "x"},
             Row{.parameters = "", .before = "var x = job()", .scrutinee = "x"},
             Row{.parameters = "edit c: Cell", .before = "", .scrutinee = "c.job"},
             Row{.parameters = "edit v: Vec<Job>", .before = "", .scrutinee = "v[0]"},
             Row{.parameters = "edit v: ViewMut<Job>", .before = "", .scrutinee = "v[0]"},
             Row{.parameters = "edit v: ViewMut<Cell>", .before = "", .scrutinee = "v[1..][0].job"},
             Row{.parameters = "edit p: Vec<Job>",
                 .before = "let w: ViewMut<Job> = p",
                 .scrutinee = "w[0]"},
         }) {
        for (const std::string_view use :
             {"reset(edit a)", "a[0] = 1", "a = fresh()", "fill(a[1..])", "a.clear()",
              "_ = replace(edit a, fresh())", "let w: ViewMut<u8> = a\nw[0] = 1"}) {
            SCOPED_TRACE(std::format("{}: {}", scrutinee, use));
            EXPECT_EQ(found_in_match(parameters, before,
                                     std::format("match edit {} {{\n.both(a, _) => {{ {} }}\n"
                                                 ".idle => {{}}\n}}",
                                                 scrutinee, use)),
                      Founds{});
        }
    }
    // Of what a pattern lends to edit, in turn.
    EXPECT_EQ(found_in_match("edit o: Option<Job>", "",
                             "match edit o { .some(a) => match edit a { .both(b, _) => b.clear(), "
                             "_ => {} }, .none => {} }"),
              Founds{});
}

// Row 2: a Copy payload is copied, and its binding is no `var`.
TEST(OwnershipMutability, ACopyPayloadOfAMatchEditIsNotAssigned) {
    EXPECT_EQ(
        found_in_match("edit x: Job", "", "match edit x {\n.both(_, n) => { n = 2 }\n_ => {}\n}"),
        Founds{immutable(3, "n = 2", fixed("n"))});
}

}  // namespace
