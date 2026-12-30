// The counter of conservative rejections: the errors that only the whole-owner rule causes, as the
// loan and the access are of different fields (reference, Whole-owner conflicts), and those that
// only the rule of one origin causes (reference, Origin of a returned view; ADR 0017). Over the
// corpus, and over source texts. Each expected count is worked out by hand.
#include "accepted_programs.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <format>
#include <initializer_list>
#include <print>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace ownership = nex::analysis::ownership;

constexpr std::string_view kHelpers{"struct Pair { first: Vec<u8>, second: Vec<u8> }\n"
                                    "struct Outer { a: Pair, b: Pair }\n"
                                    "fn exchange(edit a: Vec<u8>, edit b: Vec<u8>) { }\n"
                                    "fn three(a: Vec<u8>, b: Vec<u8>, edit c: Vec<u8>) { }\n"
                                    "fn resize(edit packet: Vec<u8>, n: usize) { }\n"
                                    "fn empty_out(edit packet: Vec<u8>) -> usize { return 0 }\n"};

// All that a diagnostic says, to compare two lists of them.
[[nodiscard]] std::vector<std::string> said(const std::vector<nex::Diagnostic>& diagnostics) {
    const auto at = [](nex::Span span) { return std::format("{}..{}", span.begin, span.end); };
    std::vector<std::string> all;
    for (const nex::Diagnostic& diagnostic : diagnostics) {
        std::string one =
            std::format("{} {} {}", diagnostic.code.text(),
                        at(std::get<nex::Span>(diagnostic.primary)), diagnostic.message);
        for (const nex::RelatedLocation& related : diagnostic.related) {
            one += std::format("; {} {}", at(related.span), related.message);
        }
        all.push_back(std::move(one));
    }
    return all;
}

// The counts of a program, whose errors must be those that check gives.
[[nodiscard]] ownership::Rejections counted(const analysis_fixture::Typed& typed) {
    const auto found = ownership::count_rejections(typed.checked.map, typed.checked.package,
                                                   typed.checked.resolution, typed.analysis);
    const auto checked =
        ownership::check(typed.checked.map, typed.checked.package, typed.checked.resolution,
                         typed.analysis, nex::kNoDiagnosticLimit);
    if (!found || !checked) {
        ADD_FAILURE() << "a graph does not verify";
        return {};
    }
    EXPECT_EQ(said(found->diagnostics), said(*checked));
    return *found;
}

// The errors of a program after the helpers, and those of them that are conservative.
struct Counted {
    std::string_view text;
    std::size_t errors{};
    std::size_t disjoint_fields{};
    std::size_t several_origins{};
};

void expect_counted(const std::initializer_list<Counted> programs) {
    for (const Counted& program : programs) {
        const analysis_fixture::Typed typed = analysis_fixture::type_check(
            {{.path = "main", .text = std::format("{}{}", kHelpers, program.text)}});
        ASSERT_TRUE(typed.checked.resolution.diagnostics.empty() &&
                    typed.analysis.diagnostics.empty())
            << program.text;
        const ownership::Rejections found = counted(typed);
        EXPECT_EQ(found.diagnostics.size(), program.errors) << program.text;
        EXPECT_EQ(found.disjoint_fields, program.disjoint_fields) << program.text;
        EXPECT_EQ(found.several_origins, program.several_origins) << program.text;
    }
}

TEST(OwnershipCorpus, TwoArgumentsOfDifferentFieldsAreConservative) {
    expect_counted({
        {.text = "fn f(edit p: Pair) { exchange(p.first, p.second) }\n",
         .errors = 1,
         .disjoint_fields = 1},
        {.text = "fn f(edit p: Pair) { exchange(p.first, p.first) }\n",
         .errors = 1,
         .disjoint_fields = 0},
        {.text = "fn f(edit p: Outer) { exchange(p.a.first, p.b.first) }\n",
         .errors = 1,
         .disjoint_fields = 1},
        {.text = "fn f(edit p: Outer) { exchange(p.a.first, p.a.first) }\n",
         .errors = 1,
         .disjoint_fields = 0},
        // The third overlaps the second, though not the first one that it is compared with.
        {.text = "fn f(edit p: Pair) { three(p.first, p.second, p.second) }\n",
         .errors = 1,
         .disjoint_fields = 0},
    });
}

TEST(OwnershipCorpus, AnEditInsideAnOperandIsConservativeForAnotherField) {
    expect_counted({
        {.text = "fn f(edit p: Pair) { resize(p.first, empty_out(p.second)) }\n",
         .errors = 1,
         .disjoint_fields = 1},
        {.text = "fn f(edit p: Pair) { resize(p.first, empty_out(p.first)) }\n",
         .errors = 1,
         .disjoint_fields = 0},
    });
}

TEST(OwnershipCorpus, ALiveViewIsConservativeForAnotherField) {
    expect_counted({
        {.text =
             "fn f(edit p: Pair) {\n let v = p.first[..]\n resize(p.second, 0)\n print(v.len)\n}\n",
         .errors = 1,
         .disjoint_fields = 1},
        {.text =
             "fn f(edit p: Pair) {\n let v = p.first[..]\n resize(p.first, 0)\n print(v.len)\n}\n",
         .errors = 1,
         .disjoint_fields = 0},
        // Either of two live views of the same field makes it a true conflict.
        {.text = "fn f(edit p: Pair) {\n let v = p.first[..]\n let w = p.second[..]\n"
                 " resize(p.first, 0)\n print(v.len)\n print(w.len)\n}\n",
         .errors = 1,
         .disjoint_fields = 0},
        {.text = "fn f(edit p: Pair) {\n let v = p.first[..]\n let w = p.second[..]\n"
                 " resize(p.second, 0)\n print(v.len)\n print(w.len)\n}\n",
         .errors = 1,
         .disjoint_fields = 0},
        // A write of an element, through the borrow of its field.
        {.text = "fn f(edit p: Pair) {\n let v = p.first[..]\n p.second[0] = 1\n print(v.len)\n}\n",
         .errors = 1,
         .disjoint_fields = 1},
        {.text = "fn f(edit p: Pair) {\n let v = p.first[..]\n p.first[0] = 1\n print(v.len)\n}\n",
         .errors = 1,
         .disjoint_fields = 0},
        // One view of either field.
        {.text = "fn f(edit p: Pair, c: Option<u8>) {\n"
                 " let v = match c { .some(_) => p.first[..], .none => p.second[..] }\n"
                 " resize(p.second, 0)\n print(v.len)\n}\n",
         .errors = 1,
         .disjoint_fields = 0},
        {.text = "fn f(edit p: Pair) {\n let w: ViewMut<u8> = p.first\n print(p.second.len)\n"
                 " print(w.len)\n}\n",
         .errors = 1,
         .disjoint_fields = 1},
        {.text = "fn f(edit p: Pair) {\n let w: ViewMut<u8> = p.first\n print(p.first.len)\n"
                 " print(w.len)\n}\n",
         .errors = 1,
         .disjoint_fields = 0},
    });
}

TEST(OwnershipCorpus, EachErrorIsCountedByItself) {
    expect_counted({
        {.text = "fn f(edit p: Pair) {\n exchange(p.first, p.second)\n"
                 " exchange(p.first, p.first)\n}\n",
         .errors = 2,
         .disjoint_fields = 1},
        {.text = "fn f(take p: Vec<u8>) {\n let q = p\n print(p.len)\n}\n",
         .errors = 1,
         .disjoint_fields = 0},
        {.text = "fn f(edit p: Pair) { resize(p.first, 0) }\n", .errors = 0, .disjoint_fields = 0},
    });
}

TEST(OwnershipCorpus, AReturnFromAnotherEligibleParameterIsConservative) {
    expect_counted({
        {.text = "fn f(a: View<u8>, edit p: Pair) -> View<u8> from a { return p.first[..] }\n",
         .errors = 1,
         .several_origins = 1},
        {.text = "fn f(p: Pair) -> View<u8> { return p.first[..] }\n",
         .errors = 1,
         .several_origins = 1},
        // `from` may name what holds a type parameter by value, and so what a call borrows of it.
        {.text = "interface Bytes { fn all() -> View<u8> }\n"
                 "fn f<T: Bytes>(t: T) -> View<u8> { return t.all() }\n",
         .errors = 1,
         .several_origins = 1},
        {.text = "interface Bytes { fn all() -> View<u8> }\n"
                 "fn f<T: Bytes>(take t: T) -> View<u8> { return t.all() }\n",
         .errors = 1,
         .several_origins = 0},
        // What outlives its owner is wrong under every rule.
        {.text = "fn f(a: View<u8>, take p: Pair) -> View<u8> from a { return p.first[..] }\n",
         .errors = 1,
         .several_origins = 0},
        // Each cause by itself.
        {.text = "fn f(a: View<u8>, edit p: Pair) -> View<u8> from a {\n"
                 " exchange(p.first, p.second)\n return p.first[..]\n}\n",
         .errors = 2,
         .disjoint_fields = 1,
         .several_origins = 1},
    });
}

// That a call may store a view is no cause of its own: a store of the same view has the same
// counts.
TEST(OwnershipCorpus, ACallThatMayStoreAViewAddsNoCause) {
    constexpr std::string_view kPut{
        "fn put(edit w: ViewMut<View<u8>>, v: View<u8>) { }\n"
        "fn put_all(edit w: ViewMut<View<u8>>, b: Vec<u8>) { }\n"
        "fn f(edit w: ViewMut<View<u8>>, edit p: Pair, take q: Vec<u8>) {\n "};
    for (const std::string_view store :
         {"w[0] = p.first[..]", "put(w, p.first[..])", "put(w, p.first)", "put_all(w, p.first)"}) {
        const std::string same = std::format("{}{}\n p.first.clear()\n}}\n", kPut, store);
        // Only the whole-owner rule is in the way of the other field.
        const std::string other = std::format("{}{}\n p.second.clear()\n}}\n", kPut, store);
        expect_counted({{.text = same, .errors = 1, .disjoint_fields = 0},
                        {.text = other, .errors = 1, .disjoint_fields = 1}});
    }
    for (const std::string_view store : {"w[0] = q[..]", "put(w, q)", "put_all(w, q)"}) {
        const std::string ends = std::format("{}{}\n}}\n", kPut, store);
        expect_counted({{.text = ends, .errors = 1}});
    }
}

// A program counts when all its errors are conservative.
TEST(OwnershipCorpus, TheCorpusHasFiveConservativeRejections) {
    std::set<std::string> conservative;
    ownership::Rejections total;
    for (const accepted_programs::Program& program : accepted_programs::corpus()) {
        if (!program.name.starts_with("fail/")) {
            continue;
        }
        const ownership::Rejections found = counted(program.typed);
        const std::size_t errors = found.diagnostics.size();
        if (errors != 0 && found.disjoint_fields + found.several_origins == errors) {
            conservative.insert(program.name);
            total.disjoint_fields += found.disjoint_fields;
            total.several_origins += found.several_origins;
        }
    }
    std::println("conservative rejections: {} program(s); by cause: disjoint fields {}, more than "
                 "one origin {}",
                 conservative.size(), total.disjoint_fields, total.several_origins);
    EXPECT_EQ(conservative, (std::set<std::string>{"fail/exchange_disjoint_fields.nex",
                                                   "fail/return_binding_with_other_origin.nex",
                                                   "fail/select_field_returns_scratch.nex",
                                                   "fail/struct_parameter_not_named.nex",
                                                   "fail/type_parameter_not_named.nex"}));
    EXPECT_EQ(total.disjoint_fields, 1U);
    EXPECT_EQ(total.several_origins, 4U);
}

}  // namespace
