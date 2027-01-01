// Loans inside one statement: an edit of what is lent (NX0204) and a move of it (NX0203), at calls,
// stores, indices and spreads. Views that live on: an edit or a move of their owner (NX0201), and a
// read of it under a ViewMut (NX0209) (reference, Evaluation order, Edit exclusivity, Borrow
// lifetime and last use, and Whole-owner conflicts; ADR 0017). Views that outlive what they view
// (NX0202) (reference, A view must not outlive its owner, and Temporary owners; ADR 0019). Returned
// views of another origin than the signature gives (NX0205) (reference, Every return must match the
// origin). Each expected place and text is written from them by hand.
#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/loans.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "analysis_fixture.hpp"
#include "expect_same.hpp"
#include "flow_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <ostream>
#include <print>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace ownership = nex::analysis::ownership;

// On lines of their own before each program.
constexpr std::string_view kHelpers{
    "enum E { bad }\n"
    "struct Pair { first: Vec<u8>, second: Vec<u8> }\n"
    "struct Counts { n: usize, m: usize }\n"
    // A ViewMut of views that a local can hold, and move.
    "fn again(edit w: ViewMut<View<u8>>) -> ViewMut<View<u8>> { return again(w) }\n"
    "fn append(edit dst: Vec<u8>, src: Vec<u8>) { }\n"
    "fn append_view(edit dst: Vec<u8>, src: View<u8>) { }\n"
    "fn exchange(edit a: Vec<u8>, edit b: Vec<u8>) { }\n"
    "fn write_both(edit a: ViewMut<u8>, edit b: ViewMut<u8>) { }\n"
    "fn fill_n(edit w: ViewMut<u8>, n: usize) { }\n"
    "fn give(edit a: Vec<u8>, take b: Vec<u8>) { }\n"
    "fn read_n(a: Vec<u8>, n: usize) { }\n"
    "fn view_n(v: View<u8>, n: usize) { }\n"
    "fn n_view(n: usize, v: View<u8>) { }\n"
    "fn maybe_n(v: Option<View<u8>>, n: usize) { }\n"
    "fn view_give(v: View<u8>, take b: Vec<u8>) { }\n"
    "fn two_views(a: View<u8>, b: View<u8>) { }\n"
    "fn put(edit cell: u8, n: usize) { }\n"
    "fn resize(edit packet: Vec<u8>, n: usize) { }\n"
    "fn empty_out(edit packet: Vec<u8>) -> usize { return 0 }\n"
    "fn empty_view(edit w: ViewMut<u8>) -> usize { return 0 }\n"
    "fn byte_of(edit packet: Vec<u8>) -> u8 { return 0 }\n"
    "fn peek_len(packet: Vec<u8>) -> usize { return packet.len }\n"
    "fn consume_len(take packet: Vec<u8>) -> usize { return packet.len }\n"
    "fn consume_byte(take packet: Vec<u8>) -> u8 { return 0 }\n"
    "fn replace(edit data: Vec<u8>, take other: Vec<u8>) -> usize { return 0 }\n"
    "fn change(edit a: [u8; 2]) -> u8 { return 0 }\n"
    "fn empty_all(edit all: Vec<Vec<u8>>) -> usize { return 0 }\n"
    "fn byte_all(edit all: Vec<Vec<u8>>) -> u8 { return 0 }\n"
    "fn eat_all(take all: Vec<Vec<u8>>) -> usize { return 0 }\n"
    "fn mix(edit all: Vec<Vec<u8>>, one: Vec<u8>) { }\n"
    "fn pass(take b: Vec<u8>) -> Vec<u8> { return b }\n"
    "fn payload(v: View<u8>) -> View<u8> throws(E) { return v }\n"
    "fn g() -> usize throws(E) { return 1 }\n"
    // What a call gives back is borrowed from its origin alone.
    "fn nothing() { }\n"
    "fn head(v: View<u8>) -> View<u8> { return v }\n"
    "fn whole(b: Vec<u8>) -> View<u8> { return b }\n"
    "fn pair_of(a: [u8; 2]) -> View<u8> { return a }\n"
    "fn text(s: String) -> str { return \"\" }\n"
    "fn viewed(edit b: Vec<u8>) -> View<u8> { return b }\n"
    "fn maybe(b: Vec<u8>) -> Option<View<u8>> { return .some(b[..]) }\n"
    "fn forward(o: Option<View<u8>>) -> Option<View<u8>> { return o }\n"
    "fn select(a: View<u8>, b: View<u8>) -> View<u8> from a { return a }\n"
    "fn after_void(x: void, v: View<u8>) -> View<u8> { return v }\n"
    "fn whole_mut(edit b: Vec<u8>) -> ViewMut<u8> { return b }\n"
    "fn maybe_mut(edit b: Vec<u8>) -> Option<ViewMut<u8>> { return maybe_mut(b) }\n"
    "fn try_mut(edit b: Vec<u8>) -> ViewMut<u8> throws(E) { return b }\n"
    "fn cells(edit w: ViewMut<u8>) -> ViewMut<u8> { return cells(w) }\n"
    "fn try_cells(edit w: ViewMut<u8>) -> ViewMut<u8> throws(E) { return try_cells(w)? }\n"
    "fn peek(edit w: ViewMut<u8>) -> Option<View<u8>> { return .none }\n"
    "fn row(edit w: ViewMut<Vec<u8>>) -> View<u8> { return w[0] }\n"
    "fn rows(edit w: ViewMut<Vec<u8>>) -> ViewMut<Vec<u8>> { return rows(w) }\n"
    "fn try_rows(edit w: ViewMut<Vec<u8>>) -> ViewMut<Vec<u8>> throws(E) {\n"
    "    return try_rows(w)?\n}\n"
    "fn keep_rows(edit v: ViewMut<Vec<u8>>, edit out: ViewMut<View<u8>>)"
    " -> ViewMut<Vec<u8>> from v {\n    return keep_rows(v, out)\n}\n"
    // And from none.
    "fn fixed(x: Pair) -> View<u8> { return [] }\n"
    // A struct that holds storage, and one that does not, under one interface.
    "interface Bytes { fn all() -> View<u8> }\n"
    "struct Held: Bytes {\n    b: Vec<u8>\n    fn all() -> View<u8> { return b }\n"
    "    fn give(edit w: ViewMut<View<u8>>) { w[0] = b[..] }\n}\n"
    "struct Num: Bytes {\n    n: u8\n    fn all() -> View<u8> { return [] }\n"
    "    fn keep(edit w: ViewMut<View<u8>>, v: View<u8>) { w[0] = v }\n}\n"
    "struct Box<T: Bytes> {\n    value: T\n"
    "    fn all() -> View<u8> from self { return value.all() }\n}\n"
    "fn of<T: Bytes>(t: T) -> View<u8> from t { return t.all() }\n"
    // What a call may store in a ViewMut of views.
    "interface Gives { fn give(edit w: ViewMut<View<u8>>) }\n"
    "fn touch<T>(edit t: T) { }\n"
    "fn store(edit w: ViewMut<View<u8>>, v: View<u8>) { w[0] = v }\n"
    "fn store_all(edit w: ViewMut<View<u8>>, b: Vec<u8>) { w[0] = b[..] }\n"
    "fn store_deep(edit w: ViewMut<ViewMut<View<u8>>>, v: View<u8>) { w[0][0] = v }\n"
    "fn store_some(edit w: ViewMut<Option<View<u8>>>, v: Option<View<u8>>) { w[0] = v }\n"
    "fn store_mut(edit w: ViewMut<ViewMut<u8>>, edit b: Vec<u8>) {\n"
    "    let x: ViewMut<u8> = b\n    w[0] = x\n}\n"
    "fn store_first(edit w: ViewMut<View<u8>>, edit x: ViewMut<Vec<u8>>) { w[0] = x[0][..] }\n"
    "fn store_pair(edit w: ViewMut<View<u8>>, pair: Pair) { w[0] = pair.first[..] }\n"
    "fn store_of<T: Bytes>(edit w: ViewMut<View<u8>>, t: T) { w[0] = t.all() }\n"
    "fn store_box<T: Bytes>(edit w: ViewMut<View<u8>>, b: Box<T>) { w[0] = b.all() }\n"
    "fn store_byte(edit w: ViewMut<u8>, v: View<u8>) { w[0] = v[0] }\n"
    "fn store_n(edit w: ViewMut<View<u8>>, n: usize) { }\n"
    "fn look(vs: View<View<u8>>, v: View<u8>) { }\n"
    "fn stored(edit w: ViewMut<View<u8>>, v: View<u8>) -> View<u8> from w {\n"
    "    w[0] = v\n    return w[0]\n}\n"};

struct Found {
    std::int64_t line{};
    std::string at;
    std::string code;

    friend bool operator==(const Found&, const Found&) = default;

    friend std::ostream& operator<<(std::ostream& out, const Found& found) {
        std::print(out, R"({{{}, "{}", {}}})", found.line, found.at, found.code);
        return out;
    }
};

using Founds = std::vector<Found>;

// A program after the helpers, and what the checker says of it.
struct Checked {
    std::string text;
    std::vector<nex::Diagnostic> diagnostics;
};

[[nodiscard]] std::string text_at(const Checked& checked, nex::Span span) {
    return checked.text.substr(span.begin, span.end - span.begin);
}

// The program must have no other error.
[[nodiscard]] Checked check(std::string_view program,
                            std::size_t limit = nex::kDefaultMaxDiagnostics) {
    Checked checked{.text = std::format("{}{}", kHelpers, program), .diagnostics = {}};
    const analysis_fixture::Typed typed =
        analysis_fixture::type_check({{.path = "main", .text = checked.text}});
    if (!typed.checked.resolution.diagnostics.empty() || !typed.analysis.diagnostics.empty()) {
        ADD_FAILURE() << "the program has another error\n" << program;
        for (const nex::Diagnostic& diagnostic : typed.analysis.diagnostics) {
            ADD_FAILURE() << diagnostic.code.text() << ": " << diagnostic.message;
        }
        return checked;
    }
    auto found = ownership::check(typed.checked.map, typed.checked.package,
                                  typed.checked.resolution, typed.analysis, limit);
    if (!found) {
        ADD_FAILURE() << found.error() << "\n" << program;
        return checked;
    }
    checked.diagnostics = std::move(*found);
    return checked;
}

[[nodiscard]] Founds found_in(std::string_view program,
                              std::size_t limit = nex::kDefaultMaxDiagnostics) {
    const Checked checked = check(program, limit);
    Founds founds;
    for (const nex::Diagnostic& diagnostic : checked.diagnostics) {
        const nex::Span span = std::get<nex::Span>(diagnostic.primary);
        // The lines of the program that end before the span.
        const std::string_view before =
            std::string_view{checked.text}.substr(0, span.begin).substr(kHelpers.size());
        founds.push_back({.line = std::ranges::count(before, '\n') + 1,
                          .at = text_at(checked, span),
                          .code = std::string{diagnostic.code.text()}});
    }
    return founds;
}

struct Rejected {
    std::string_view text;
    Founds found;
};

void expect_rejected(const std::vector<Rejected>& programs) {
    for (const auto& [text, found] : programs) {
        EXPECT_EQ(found_in(text), found) << text;
    }
}

// A program over several lines of a list, which clang-tidy could take for a missing comma.
using Text = std::string_view;

void expect_clean(const std::vector<std::string_view>& programs) {
    for (const std::string_view text : programs) {
        EXPECT_EQ(found_in(text), Founds{}) << text;
    }
}

struct Said {
    std::string at;
    std::string message;

    friend bool operator==(const Said&, const Said&) = default;

    friend std::ostream& operator<<(std::ostream& out, const Said& said) {
        std::print(out, R"({{"{}", "{}"}})", said.at, said.message);
        return out;
    }
};

using Saids = std::vector<Said>;

// What each report of the program says, then what each of its related places says.
[[nodiscard]] Saids all_said(const Checked& checked) {
    Saids said;
    for (const nex::Diagnostic& diagnostic : checked.diagnostics) {
        said.push_back({.at = text_at(checked, std::get<nex::Span>(diagnostic.primary)),
                        .message = diagnostic.message});
        for (const nex::RelatedLocation& related : diagnostic.related) {
            said.push_back({.at = text_at(checked, related.span), .message = related.message});
        }
    }
    return said;
}

// The same, of a program with one report.
[[nodiscard]] Saids said_of(std::string_view program) {
    const Checked checked = check(program);
    EXPECT_EQ(checked.diagnostics.size(), 1U) << program;
    return all_said(checked);
}

// The line and the column of a place in the program after the helpers.
using Position = std::pair<std::int64_t, std::int64_t>;

// Where each report begins, then where each of its related places does, in the order of all_said.
[[nodiscard]] std::vector<Position> all_placed(const Checked& checked) {
    const std::string_view program = std::string_view{checked.text}.substr(kHelpers.size());
    const auto position = [program](nex::Span span) {
        const std::string_view before = program.substr(0, span.begin - kHelpers.size());
        const std::size_t line_end = before.rfind('\n');
        const std::size_t column =
            before.size() - (line_end == std::string_view::npos ? 0 : line_end + 1);
        return Position{std::ranges::count(before, '\n') + 1,
                        static_cast<std::int64_t>(column) + 1};
    };
    std::vector<Position> placed;
    for (const nex::Diagnostic& diagnostic : checked.diagnostics) {
        placed.push_back(position(std::get<nex::Span>(diagnostic.primary)));
        for (const nex::RelatedLocation& related : diagnostic.related) {
            placed.push_back(position(related.span));
        }
    }
    return placed;
}

// ----- Two arguments of one call -----

TEST(OwnershipLoans, TwoArgumentsOfOneRootConflictWhereOneEdits) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    exchange(p, p)\n}\n",
         .found = {{.line = 2, .at = "p", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    append(p, p)\n}\n",
         .found = {{.line = 2, .at = "p", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    append_view(p, p)\n}\n",
         .found = {{.line = 2, .at = "p", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    append_view(p, p[1..])\n}\n",
         .found = {{.line = 2, .at = "p[1..]", .code = "NX0204"}}},
        // The owner is the whole binding, whatever part of it each argument names.
        {.text = "fn f(edit pair: Pair) {\n    exchange(pair.first, pair.second)\n}\n",
         .found = {{.line = 2, .at = "pair.second", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    write_both(p[1..], p[..1])\n}\n",
         .found = {{.line = 2, .at = "p[..1]", .code = "NX0204"}}},
        // A take argument after one that lends.
        {.text = "fn f(take p: Vec<u8>) {\n    give(p, take p)\n}\n",
         .found = {{.line = 2, .at = "p", .code = "NX0204"}}},
        // A later argument removes from the Vec that an edit method has lent, or from the Vec that
        // holds the element it has lent.
        {.text = "fn f(edit v: Vec<u8>) throws(AllocError) {\n    v.insert(0, v.remove(1))?\n}\n",
         .found = {{.line = 2, .at = "v.remove(1)", .code = "NX0204"}}},
        {.text = "fn f(edit rows: Vec<Vec<usize>>) throws(AllocError) {\n"
                 "    rows[0].push(rows.remove(1).len)?\n}\n",
         .found = {{.line = 2, .at = "rows.remove(1).len", .code = "NX0204"}}},
    });
    expect_clean({
        "fn f(edit p: Vec<u8>, edit q: Vec<u8>) {\n    exchange(p, q)\n    append(p, q)\n"
        "    append_view(p, q[1..])\n    write_both(p, q)\n}\n",
        "fn f(p: Vec<u8>) {\n    view_n(p, peek_len(p))\n}\n",
    });
}

// insert takes its value, and a source of extend that borrows the Vec cannot be given to it, while
// what is copied out of the Vec is read before it is lent (ADR 0048).
TEST(OwnershipLoans, TheEditingMembersOfAVecLendIt) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) throws(AllocError) {\n    p.extend(p)?\n}\n",
         .found = {{.line = 2, .at = "p", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) throws(AllocError) {\n    p.extend(p[1..])?\n}\n",
         .found = {{.line = 2, .at = "p[1..]", .code = "NX0204"}}},
        {.text = "fn f(edit all: Vec<Vec<u8>>, take one: Vec<u8>) throws(AllocError) {\n"
                 "    all.insert(0, take one)?\n    _ = one.len\n}\n",
         .found = {{.line = 3, .at = "one.len", .code = "NX0203"}}},
    });
    expect_clean({"fn f(edit p: Vec<usize>, q: Vec<usize>) throws(AllocError) {\n"
                  "    p.insert(p.len, p.len)?\n    _ = p.remove(p.len)\n    p.extend(q)?\n}\n"});
}

TEST(OwnershipLoans, AViewMutBindingIsTheRootOfWhatItIsPassedFor) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n    write_both(w, w)\n}\n",
         .found = {{.line = 3, .at = "w", .code = "NX0204"}}},
        {.text = "fn f(edit w: ViewMut<u8>) {\n    write_both(w[1..], w[..1])\n}\n",
         .found = {{.line = 2, .at = "w[..1]", .code = "NX0204"}}},
        {.text = "fn f(edit w: ViewMut<u8>) {\n    w[empty_view(w)] = 1\n}\n",
         .found = {{.line = 2, .at = "empty_view(w)", .code = "NX0204"}}},
        {.text = "fn f(edit w: ViewMut<u8>) {\n    write_both(w, w)\n}\n",
         .found = {{.line = 2, .at = "w", .code = "NX0204"}}},
        // Whatever part of the binding each argument names.
        {.text = "fn f(edit w: ViewMut<ViewMut<u8>>) {\n    write_both(w[0], w[1])\n}\n",
         .found = {{.line = 2, .at = "w[1]", .code = "NX0204"}}},
    });
    expect_clean({"fn f(edit p: Vec<u8>, edit q: Vec<u8>) {\n    let w: ViewMut<u8> = p\n"
                  "    let x: ViewMut<u8> = q\n    write_both(w, x)\n    fill_n(w, w.len)\n"
                  "    w[0] = w[1]\n}\n"});
}

// ----- What an argument, an index or a right side does while something is lent -----

TEST(OwnershipLoans, ANestedEditConflictsAtTheOperandThatHasIt) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    put(p[0], 1 + empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "1 + empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    read_n(p, empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    view_n(p[1..], empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit data: Vec<u8>, take other: Vec<u8>) -> u8 {\n"
                 "    return data[replace(data, take other)]\n}\n",
         .found = {{.line = 2, .at = "replace(data, take other)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) -> u8 {\n    return p[^empty_out(p)]\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    return p[..empty_out(p)].len\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) -> u8 {\n    return p[1..][empty_out(p)]\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    p[empty_out(p)] = 1\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    p[0] = byte_of(p)\n}\n",
         .found = {{.line = 2, .at = "byte_of(p)", .code = "NX0204"}}},
        // The old value is read and the new one is written under one loan.
        {.text = "fn f(edit p: Vec<u8>) {\n    p[empty_out(p)] += byte_of(p)\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"},
                   {.line = 2, .at = "byte_of(p)", .code = "NX0204"}}},
        {.text = "fn f(edit a: [u8; 2]) -> [u8; 3] {\n    return [..a, change(a)]\n}\n",
         .found = {{.line = 2, .at = "change(a)", .code = "NX0204"}}},
    });
    expect_clean({
        Text{"fn f(edit p: Vec<u8>, x: u8) {\n    p[0] = p[1]\n    p[p.len - 1] = x\n"
             "    resize(p, p.len)\n    fill_n(p[1..], p.len)\n    resize(p, peek_len(p))\n}\n"},
        "fn f(edit a: [u8; 2]) -> [u8; 3] {\n    return [change(a), ..a]\n}\n",
        Text{"fn f(edit p: Vec<u8>, edit q: Vec<u8>) {\n    p[empty_out(q)] = byte_of(q)\n"
             "    resize(p, empty_out(q))\n}\n"},
        // Each loan ends with the call that it is for.
        "fn f(edit p: Vec<u8>) -> usize {\n    return empty_out(p) + empty_out(p)\n}\n",
        // The operand is read before the edit, and holds no loan.
        "fn f(edit p: Vec<u8>) {\n    put(p[0], 1)\n    var n = p[0]\n    n += byte_of(p)\n}\n",
    });
}

TEST(OwnershipLoans, ANestedMoveConflictsAtTheOperandThatHasIt) {
    expect_rejected({
        {.text = "fn f(take p: Vec<u8>) {\n    resize(p, consume_len(take p))\n}\n",
         .found = {{.line = 2, .at = "consume_len(take p)", .code = "NX0203"}}},
        {.text = "fn f(take p: Vec<u8>) -> u8 {\n    return p[consume_len(take p)]\n}\n",
         .found = {{.line = 2, .at = "consume_len(take p)", .code = "NX0203"}}},
        {.text = "fn f(take p: Vec<u8>) {\n    p[consume_len(take p)] = 1\n}\n",
         .found = {{.line = 2, .at = "consume_len(take p)", .code = "NX0203"}}},
        {.text = "fn f(take p: Vec<u8>) {\n    p[0] = consume_byte(take p)\n}\n",
         .found = {{.line = 2, .at = "consume_byte(take p)", .code = "NX0203"}}},
        // The match is the argument, and moves p inside it.
        {.text = "fn f(take p: Vec<u8>, take q: Vec<u8>, o: Option<usize>) {\n"
                 "    give(p, match o { .some(_) => p, .none => q })\n}\n",
         .found = {{.line = 2, .at = "match o { .some(_) => p, .none => q }", .code = "NX0203"}}},
    });
    expect_clean({"fn f(take p: Vec<u8>, take q: Vec<u8>) {\n    p[0] = 1\n"
                  "    resize(q, consume_len(take p))\n}\n"});
}

// A view that an argument forms is held for the arguments after it, also inside another value.
TEST(OwnershipLoans, ACallHoldsTheViewsOfItsArgumentsUntilItIsMade) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    view_n(p[..], empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(take p: Vec<u8>) {\n    view_n(p[..], consume_len(take p))\n}\n",
         .found = {{.line = 2, .at = "consume_len(take p)", .code = "NX0203"}}},
        // A take argument is the move itself.
        {.text = "fn f(take p: Vec<u8>) {\n    view_give(p[..], take p)\n}\n",
         .found = {{.line = 2, .at = "p", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    maybe_n(.some(p[..1]), empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>, o: Option<usize>) {\n"
                 "    view_n(match o { .some(_) => p[..], .none => p[1..] }, empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
    });
    expect_clean({
        "fn f(edit p: Vec<u8>) {\n    view_n(p[..], p.len)\n}\n",
        "fn f(p: Vec<u8>) {\n    two_views(p[..1], p[1..])\n}\n",
        // What is only read holds nothing, and what is done before the view is formed is over.
        Text{"fn f(edit p: Vec<u8>) {\n    _ = Counts { n: p.len, m: empty_out(p) }.n\n"
             "    n_view(empty_out(p), p[..])\n}\n"},
        Text{"fn f(edit p: Vec<u8>, edit q: Vec<u8>) {\n"
             "    view_n(p[..], empty_out(q))\n}\n"},
        Text{"fn f(edit p: Vec<u8>) {\n    view_n(p[..], g() catch |e| {\n"
             "        p.clear()\n        return\n    })\n}\n"},
    });
}

// A ViewMut is formed only for an edit parameter, a return and an initializer, so neither a payload
// nor an assignment forms one. The rules of loans count on it: only an edit argument edits what it
// views.
TEST(OwnershipLoans, NoViewMutIsFormedForAPayloadOrAnAssignment) {
    for (const std::string_view statement :
         {"let o: Option<ViewMut<u8>> = .some(p)", "let o: Option<ViewMut<u8>> = .some(p[1..])",
          "var w: ViewMut<u8> = p\n    w = p"}) {
        const analysis_fixture::Typed typed = analysis_fixture::type_check(
            {{.path = "main",
              .text =
                  std::format("{}fn f(edit p: Vec<u8>) {{\n    {}\n}}\n", kHelpers, statement)}});
        ASSERT_EQ(typed.analysis.diagnostics.size(), 1U) << statement;
        EXPECT_EQ(typed.analysis.diagnostics.front().code.text(), "NX0401") << statement;
    }
    expect_clean({"fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n    let y = w\n"
                  "    let x: ViewMut<u8> = p\n    let z = x\n    view_n(p[..], p.len)\n"
                  "    view_n(p[1..], peek_len(p))\n}\n"});
}

// One access under two loans is one report, at the innermost; the call around it is another access.
TEST(OwnershipLoans, EachAccessIsReportedOnce) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    read_n(p, p[empty_out(p)..].len)\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    read_n(p, empty_out(p) + empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "empty_out(p) + empty_out(p)", .code = "NX0204"}}},
    });
}

// ----- Across blocks -----

TEST(OwnershipLoans, ALoanLastsOnEachPathToWhatItIsFor) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    resize(p, g() catch empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "g() catch empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>, o: Option<usize>) {\n"
                 "    put(p[0], match o { .some(_) => empty_out(p), .none => 0 })\n}\n",
         .found = {{.line = 2,
                    .at = "match o { .some(_) => empty_out(p), .none => 0 }",
                    .code = "NX0204"}}},
        // What each arm forms is lent once the match has a value.
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<usize>) {\n"
                 "    write_both(match o { .some(_) => p, .none => q }, q)\n}\n",
         .found = {{.line = 2, .at = "q", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<usize>) {\n"
                 "    fill_n(match o { .some(_) => p, .none => q }, empty_out(q))\n}\n",
         .found = {{.line = 2, .at = "empty_out(q)", .code = "NX0204"}}},
    });
    expect_clean({
        // The way through the edit returns, so it never reaches the call.
        "fn f(edit p: Vec<u8>) {\n    resize(p, g() catch |e| {\n        p.clear()\n"
        "        return\n    })\n}\n",
        "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<usize>) {\n"
        "    resize(p, match o { .some(_) => empty_out(q), .none => p.len })\n}\n",
        "fn f(edit p: Vec<u8>, n: usize) {\n    for i in 0..n {\n"
        "        resize(p, g() catch i)\n        p.clear()\n    }\n}\n",
    });
}

// More loans at once than one walk follows: the first and the last of them are both seen.
TEST(OwnershipLoans, ManyLoansAreToldApart) {
    constexpr std::size_t kVecs = 150;
    std::string all = "fn all(";
    std::string text = "fn f(o: Option<usize>";
    std::string call = "    all(";
    for (std::size_t at = 0; at < kVecs; ++at) {
        std::format_to(std::back_inserter(all), "b{}: Vec<u8>, ", at);
        std::format_to(std::back_inserter(text), ", edit b{}: Vec<u8>", at);
        std::format_to(std::back_inserter(call), "b{}, ", at);
    }
    all += "x: usize, y: usize, z: usize) { }\n";
    text += ", edit other: Vec<u8>) {\n";
    const auto edit = [](std::string_view name) {
        return std::format("match o {{ .some(_) => empty_out({}), .none => 0 }}", name);
    };
    const std::string first = edit("b0");
    const std::string last = edit("b149");
    EXPECT_EQ(found_in(std::format("{}{}{}{}, {}, {})\n}}\n", all, text, call, first, edit("other"),
                                   last)),
              (Founds{{.line = 3, .at = first, .code = "NX0204"},
                      {.line = 3, .at = last, .code = "NX0204"}}));
}

TEST(OwnershipLoans, CodeThatIsNotReachedIsSilent) {
    expect_clean({"fn f(edit p: Vec<u8>) {\n    return\n    exchange(p, p)\n"
                  "    p[empty_out(p)] = 1\n}\n"});
}

// ----- Live views -----

TEST(OwnershipLoans, ALiveViewBlocksEveryEditAndMoveOfItsOwner) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    let v = p[..2]\n    p.clear()\n"
                 "    return v.len\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    let v: View<u8> = p\n    p[0] = 1\n"
                 "    return v.len\n}\n",
         .found = {{.line = 3, .at = "p[0] = 1", .code = "NX0201"}}},
        {.text = "fn f(take p: Vec<u8>, take q: Vec<u8>) -> usize {\n    let v = p[..2]\n"
                 "    p = q\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "p = q", .code = "NX0201"}}},
        {.text = "fn f(take p: Vec<u8>) -> usize {\n    let v = p[..2]\n    let b = p\n"
                 "    return v.len + b.len\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    let v = p[..2]\n"
                 "    let w: ViewMut<u8> = p\n    w[0] = 1\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        // A range is edited at the argument that names it.
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    let v = p[..2]\n    fill_n(p[2..], 1)\n"
                 "    return v.len\n}\n",
         .found = {{.line = 3, .at = "p[2..]", .code = "NX0201"}}},
        // The owner is the whole binding.
        {.text = "fn f(edit pair: Pair) -> usize {\n    let v: View<u8> = pair.first\n"
                 "    pair.second.clear()\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "pair.second.clear", .code = "NX0201"}}},
        // The move of a take argument comes before the later argument reads the view.
        {.text =
             "fn take_then(take p: Vec<u8>, n: usize) { }\n"
             "fn f(take p: Vec<u8>) {\n    let v: View<u8> = p\n    take_then(take p, v.len)\n}\n",
         .found = {{.line = 4, .at = "p", .code = "NX0201"}}},
        // Each access has its own report.
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    let v = p[..2]\n    p.clear()\n"
                 "    p[0] = 1\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"},
                   {.line = 4, .at = "p[0] = 1", .code = "NX0201"}}},
    });
    expect_clean({
        // Reads, and edits after the last use or of another owner.
        "fn f(edit p: Vec<u8>, edit q: Vec<u8>) -> usize {\n    let v = p[..2]\n"
        "    let n = p.len + peek_len(p) + usize(p[0])\n    q.clear()\n    let u: View<u8> = p\n"
        "    let size = v.len + u.len + n\n    p.clear()\n    return size\n}\n",
        // The view is read before the exclusive access begins, or before the move.
        "fn sized(n: usize, take p: Vec<u8>) { }\nfn f(take p: Vec<u8>) {\n"
        "    let v: View<u8> = p\n    resize(p, v.len)\n    let u: View<u8> = p\n"
        "    sized(u.len, take p)\n}\n",
        // A write is made at the store.
        "fn f(edit p: Vec<u8>) {\n    let v: View<u8> = p\n    p[0] = v[0]\n"
        "    let u: View<u8> = p\n    p[u.len - 1] = 1\n}\n",
        // A view that is never used is dead at once, and so is a view of static data.
        "fn f(edit p: Vec<u8>) -> usize {\n    let v: View<u8> = p\n    p.clear()\n"
        "    let s: View<u8> = [1, 2]\n    p.clear()\n    return s.len\n}\n",
    });
}

TEST(OwnershipLoans, RebindingAViewReleasesItsOwner) {
    expect_clean({
        "fn f(edit p: Vec<u8>, q: Vec<u8>) -> usize {\n    var v: View<u8> = p\n"
        "    v = q[..]\n    p.clear()\n    return v.len\n}\n",
        // Each pass binds it again before it is read, or before the next one starts.
        "fn f(edit p: Vec<u8>, q: Vec<u8>, n: usize) {\n    var v: View<u8> = p\n"
        "    for _ in 0..n {\n        _ = v.len\n        v = q[..]\n        p.clear()\n    }\n}\n",
        "fn f(edit p: Vec<u8>, n: usize) {\n    for _ in 0..n {\n        let v = p[..]\n"
        "        _ = v.len\n        p.clear()\n    }\n}\n",
    });
    expect_rejected({
        {.text = "fn f(p: Vec<u8>, edit q: Vec<u8>) -> usize {\n    var v: View<u8> = p\n"
                 "    v = q[..]\n    q.clear()\n    return v.len\n}\n",
         .found = {{.line = 4, .at = "q.clear", .code = "NX0201"}}},
        // The view of the right side is still that of p.
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    var v: View<u8> = p\n    v = v[1..]\n"
                 "    p.clear()\n    return v.len\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"}}},
        // On one of the two ways it is not bound again.
        {.text = "fn f(edit p: Vec<u8>, q: Vec<u8>, flag: bool) -> usize {\n"
                 "    var v: View<u8> = p\n    if flag {\n        v = q[..]\n        p.clear()\n"
                 "    }\n    p.clear()\n    return v.len\n}\n",
         .found = {{.line = 7, .at = "p.clear", .code = "NX0201"}}},
    });
}

TEST(OwnershipLoans, AViewThatJoinsTwoOwnersBlocksBoth) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>, flag: bool) -> usize {\n"
                 "    var v: View<u8> = p\n    if flag {\n        v = q[..]\n    }\n"
                 "    p.clear()\n    q.clear()\n    return v.len\n}\n",
         .found = {{.line = 6, .at = "p.clear", .code = "NX0201"},
                   {.line = 7, .at = "q.clear", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<usize>) -> usize {\n"
                 "    let v = match o { .some(_) => p[..], .none => q[..] }\n"
                 "    p.clear()\n    q.clear()\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"},
                   {.line = 4, .at = "q.clear", .code = "NX0201"}}},
        // The fallback alone has a known owner.
        {.text =
             "fn part(v: View<u8>) -> View<u8> throws(E) { return v }\n"
             "fn f(v: View<u8>, take p: Vec<u8>) -> usize {\n"
             "    let u = part(v) catch p[..]\n    _ = consume_len(take p)\n    return u.len\n}\n",
         .found = {{.line = 4, .at = "p", .code = "NX0201"}}},
        // What a pattern binds is a view of the same owner.
        {.text = "fn f(edit p: Vec<u8>) {\n    let o: Option<View<u8>> = .some(p[..])\n"
                 "    match o {\n        .some(v) => {\n            p.clear()\n"
                 "            _ = v.len\n        }\n        .none => { p.clear() }\n    }\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
    });
    // An arm that does not take the view does not hold it.
    expect_clean({"fn f(edit p: Vec<u8>, q: Vec<u8>, o: Option<usize>) {\n"
                  "    let v: View<u8> = p\n"
                  "    view_n(match o { .some(_) => v, .none => q[empty_out(p)..] }, 1)\n}\n"});
}

TEST(OwnershipLoans, AViewUsedOnTheNextPassHasOneReport) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>, n: usize) {\n    let v: View<u8> = p\n"
                 "    for _ in 0..n {\n        _ = v.len\n        p.clear()\n    }\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        // Two loops, and a view that each pass may bind again.
        {.text = "fn f(edit p: Vec<u8>, q: Vec<u8>, n: usize, flag: bool) {\n"
                 "    var v: View<u8> = q\n    for _ in 0..n {\n        for _ in 0..n {\n"
                 "            _ = v.len\n            if flag {\n                v = p[..]\n"
                 "            }\n        }\n        p.clear()\n    }\n}\n",
         .found = {{.line = 10, .at = "p.clear", .code = "NX0201"}}},
        // The rule for a move in a loop would report the same move.
        {.text =
             "fn f(take p: Vec<u8>, n: usize) {\n    let v: View<u8> = p\n"
             "    for _ in 0..n {\n        _ = consume_len(take p)\n        _ = v.len\n    }\n}\n",
         .found = {{.line = 4, .at = "p", .code = "NX0201"}}},
    });
}

// A use, though the binding is not used again: the operand is a view until the instruction is done.
TEST(OwnershipLoans, ANamedViewThatWaitsInAnOperandIsLive) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    let v: View<u8> = p\n"
                 "    maybe_n(.some(v), empty_out(p))\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    let v: View<u8> = p\n"
                 "    view_n(v, empty_out(p))\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    let v: View<u8> = p\n"
                 "    view_n(v[1..], empty_out(p))\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n"
                 "    fill_n(w, empty_out(p))\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        {.text = "fn f(take p: Vec<u8>) {\n    let v: View<u8> = p\n"
                 "    view_n(v, consume_len(take p))\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        // Through the value of a match, across its blocks.
        {.text = "fn f(edit p: Vec<u8>, q: Vec<u8>, o: Option<usize>) {\n"
                 "    let v: View<u8> = p\n"
                 "    view_n(match o { .some(_) => v, .none => q[..] }, empty_out(p))\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        // One edit under a named view and under a loan of the call.
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    let v: View<u8> = p\n"
                 "    read_n(p, empty_out(p))\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
    });
    expect_clean({
        "fn f(edit p: Vec<u8>) {\n    let v: View<u8> = p\n"
        "    n_view(v.len + empty_out(p), p[..])\n}\n",
        "fn f(edit p: Vec<u8>, edit q: Vec<u8>) {\n    let v: View<u8> = p\n"
        "    view_n(v, empty_out(q))\n}\n",
    });
}

// An element is no view, but what is borrowed of it through a named view waits as a view does.
TEST(OwnershipLoans, AnElementBorrowedThroughANamedViewWaitsAsAViewDoes) {
    struct Waiting {
        std::string_view view;
        std::string_view statement;
        Founds found;
    };

    constexpr std::string_view kViews{"let vs: View<Vec<u8>> = p"};
    constexpr std::string_view kViewMut{"let w: ViewMut<Vec<u8>> = p"};
    const Founds edited{{.line = 3, .at = "p", .code = "NX0201"}};
    for (const auto& [view, statement, found] :
         {Waiting{.view = kViews, .statement = "_ = vs[0][empty_all(p)]", .found = edited},
          Waiting{.view = kViews, .statement = "_ = vs[0][empty_all(p)..].len", .found = edited},
          Waiting{.view = kViews, .statement = "read_n(vs[0], empty_all(p))", .found = edited},
          Waiting{.view = kViews, .statement = "read_n(vs[..1][0], empty_all(p))", .found = edited},
          Waiting{.view = kViews, .statement = "read_n(vs[0], eat_all(take p))", .found = edited},
          Waiting{.view = kViews, .statement = "mix(p, vs[0])", .found = edited},
          Waiting{.view = kViewMut, .statement = "w[0][1] = byte_all(p)", .found = edited},
          Waiting{.view = kViewMut, .statement = "put(w[0][1], empty_all(p))", .found = edited},
          Waiting{.view = kViewMut,
                  .statement = "resize(w[0], p.len)",
                  .found = {{.line = 3, .at = "p.len", .code = "NX0209"}}},
          // The element is only read, so the ViewMut that it is reached through is too.
          Waiting{.view = kViewMut, .statement = "read_n(w[0], p.len)", .found = {}},
          Waiting{.view = kViewMut, .statement = "resize(w[0], w.len)", .found = {}},
          Waiting{.view = kViews, .statement = "read_n(vs[0], p.len)", .found = {}},
          // What is copied out of the element waits for nothing.
          Waiting{.view = kViews, .statement = "_ = usize(vs[0][0]) + empty_all(p)", .found = {}},
          Waiting{.view = kViews, .statement = "resize(p[0], vs[0].len)", .found = {}}}) {
        EXPECT_EQ(found_in(std::format("fn f(take p: Vec<Vec<u8>>) {{\n    {}\n    {}\n}}\n", view,
                                       statement)),
                  found)
            << statement;
    }
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n"
                 "    put(w[0], empty_out(p))\n}\n",
         .found = edited},
        {.text = "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n"
                 "    put(w[0], p.len)\n}\n",
         .found = {{.line = 3, .at = "p.len", .code = "NX0209"}}},
        // A field of an element.
        {.text = "fn all(edit p: Vec<Pair>) -> usize { return 0 }\n"
                 "fn f(edit p: Vec<Pair>) {\n    let vs: View<Pair> = p\n"
                 "    read_n(vs[0].first, all(p))\n}\n",
         .found = {{.line = 4, .at = "p", .code = "NX0201"}}},
    });
    expect_clean({
        "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n    put(w[0], 1)\n}\n",
        // The element of another owner is not what the view is of.
        "fn f(edit p: Vec<u8>, b: Vec<Vec<u8>>) {\n    let v: View<u8> = p\n"
        "    _ = v.len\n    read_n(b[0], empty_out(p))\n}\n",
    });
}

// It is a store into a field of the binding that the view is reached by: it adds an owner and
// releases none.
TEST(OwnershipLoans, AViewStoredThroughAViewMutIsHeldByItsBinding) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) -> usize {\n"
                 "    w[0] = p[..]\n    p.clear()\n    return w[0].len\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<ViewMut<u8>>, edit p: Vec<u8>) {\n"
                 "    let x: ViewMut<u8> = p\n    w[0] = x\n    p.clear()\n    w[0][0] = 1\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<ViewMut<u8>>, edit p: Vec<u8>) {\n"
                 "    let x: ViewMut<u8> = p\n    w[0] = x\n    _ = p.len\n    w[0][0] = 1\n}\n",
         .found = {{.line = 4, .at = "p.len", .code = "NX0209"}}},
        // Through a range, an element of an element, and what a match chooses.
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) -> usize {\n"
                 "    w[1..][0] = p[..]\n    p.clear()\n    return w[0].len\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<ViewMut<View<u8>>>, edit p: Vec<u8>) -> usize {\n"
                 "    w[1][0] = p[..]\n    p.clear()\n    return w[0][0].len\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit a: ViewMut<View<u8>>, edit b: ViewMut<View<u8>>, edit p: Vec<u8>,"
                 " o: Option<usize>) -> usize {\n    let c = again(a)\n    let d = again(b)\n"
                 "    let w = match o { .some(_) => c, .none => d }\n    w[0] = p[..]\n"
                 "    p.clear()\n    return w[0].len\n}\n",
         .found = {{.line = 6, .at = "p.clear", .code = "NX0201"}}},
        // Another element is stored to, which releases nothing.
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, q: Vec<u8>) -> usize {\n"
                 "    w[0] = p[..]\n    w[1] = q[..]\n    p.clear()\n    return w[0].len\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"}}},
        // On one of two ways, and by an earlier pass.
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, flag: bool) -> usize {\n"
                 "    if flag {\n        w[0] = p[..]\n    }\n    p.clear()\n"
                 "    return w[0].len\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, n: usize) -> usize {\n"
                 "    for _ in 0..n {\n        p.clear()\n        w[0] = p[..]\n    }\n"
                 "    return w[0].len\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
    });
    expect_clean({
        "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    p.clear()\n"
        "    w[0] = p[..]\n    _ = p.len\n}\n",
        "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, edit q: Vec<u8>) -> usize {\n"
        "    w[0] = p[..]\n    q.clear()\n    return w[0].len\n}\n",
    });
}

// No local can own storage whose elements are views, so what a ViewMut of them views is the
// caller's, and the end of the function uses what was stored there (ADR 0019).
TEST(OwnershipLoans, WhatIsStoredThroughAViewMutIsUsedAtTheExit) {
    expect_rejected({
        {.text = "fn f(edit o: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    let w = again(o)\n"
                 "    let x = w\n    x[0] = p[..]\n    p.clear()\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit a: ViewMut<View<u8>>, edit b: ViewMut<View<u8>>, edit p: Vec<u8>,"
                 " o: Option<usize>) {\n    let c = again(a)\n    let d = again(b)\n"
                 "    let w = match o { .some(_) => c, .none => d }\n    w[0] = p[..]\n"
                 "    p.clear()\n}\n",
         .found = {{.line = 6, .at = "p.clear", .code = "NX0201"}}},
        // The scope of the local ends before the edit, and an earlier pass stores.
        {.text = "fn f(edit o: ViewMut<View<u8>>, edit p: Vec<u8>, flag: bool) {\n"
                 "    let w = again(o)\n    if flag {\n        let x = w\n        x[0] = p[..]\n"
                 "    }\n    p.clear()\n}\n",
         .found = {{.line = 7, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit o: ViewMut<View<u8>>, edit p: Vec<u8>, n: usize) {\n"
                 "    let w = again(o)\n    let x = w\n    for _ in 0..n {\n        p.clear()\n"
                 "        x[0] = p[..]\n    }\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        // The view is of what a local ViewMut leads to, which the caller has.
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<Vec<u8>>) {\n"
                 "    let all: ViewMut<Vec<u8>> = p\n    w[0] = all[0][..]\n"
                 "    all[0].clear()\n}\n",
         .found = {{.line = 4, .at = "all[0]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    w[0] = p[..]\n"
                 "    p.clear()\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        // The view stays there when the binding is moved, or is given another ViewMut.
        {.text = "fn f(edit o: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    let w = again(o)\n"
                 "    w[0] = p[..]\n    let x = w\n    p.clear()\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit o: ViewMut<View<u8>>, edit u: ViewMut<View<u8>>, edit p: Vec<u8>,"
                 " flag: bool) {\n    var w = again(o)\n    let x = again(u)\n    if flag {\n"
                 "        w[0] = p[..]\n    }\n    w = x\n    p.clear()\n}\n",
         .found = {{.line = 8, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    w[0] = p[..]\n"
                 "    p.clear()\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<ViewMut<u8>>, edit p: Vec<u8>) {\n"
                 "    let x: ViewMut<u8> = p\n    w[0] = x\n    _ = p.len\n}\n",
         .found = {{.line = 4, .at = "p.len", .code = "NX0209"}}},
        // On the way to one of the returns, and to a failure.
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, flag: bool) {\n"
                 "    if flag {\n        w[0] = p[..]\n        p.clear()\n        return\n    }\n"
                 "    p.clear()\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) throws(E) {\n"
                 "    w[0] = p[..]\n    p.clear()\n    _ = g()?\n    return\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        // Two of them, each with its owner.
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit x: ViewMut<View<u8>>, edit p: Vec<u8>,"
                 " edit q: Vec<u8>) {\n    w[0] = p[..]\n    x[0] = q[..]\n    p.clear()\n"
                 "    q.clear()\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"},
                   {.line = 5, .at = "q.clear", .code = "NX0201"}}},
    });
    expect_clean({
        // Nothing is done to the owner after the store, or only on a way that has no store.
        Text{"fn f(edit o: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    let w = again(o)\n"
             "    let x = w\n    p.clear()\n    x[0] = p[..]\n    _ = p.len\n}\n"},
        Text{"fn f(edit o: ViewMut<View<u8>>, edit p: Vec<u8>, flag: bool) {\n"
             "    let w = again(o)\n    if flag {\n        let x = w\n        x[0] = p[..]\n"
             "    } else {\n        p.clear()\n    }\n}\n"},
        // The caller has what is stored, and not the other views of the function.
        Text{"fn f(edit o: ViewMut<View<u8>>, edit p: Vec<u8>, q: Vec<u8>) {\n"
             "    let w = again(o)\n    var v = p[..]\n    v = q[..v.len]\n"
             "    w[0] = v\n    p.clear()\n}\n"},
        // It was given none before it is given another ViewMut.
        Text{"fn f(edit o: ViewMut<View<u8>>, edit u: ViewMut<View<u8>>, edit p: Vec<u8>) {\n"
             "    var w = again(o)\n    let x = again(u)\n    w = x\n    p.clear()\n"
             "    w[0] = p[..]\n}\n"},
        Text{"fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    p.clear()\n"
             "    w[0] = p[..]\n}\n"},
    });
}

// The store of what ends too early is refused, and the binding that it goes into is not refused
// again for it.
TEST(OwnershipLoans, AStoreThroughAViewMutOfWhatEndsHasOneReport) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<View<u8>>) {\n    {\n        let tmp: [u8; 1] = [1]\n"
                 "        w[0] = tmp[..]\n    }\n    _ = w[0].len\n}\n",
         .found = {{.line = 4, .at = "w[0] = tmp[..]", .code = "NX0202"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>) {\n    {\n        let tmp: [u8; 1] = [1]\n"
                 "        w[0] = tmp[..]\n    }\n}\n",
         .found = {{.line = 4, .at = "w[0] = tmp[..]", .code = "NX0202"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, take b: Vec<u8>) -> View<u8> {\n"
                 "    w[0] = b[..]\n    return w[0]\n}\n",
         .found = {{.line = 2, .at = "w[0] = b[..]", .code = "NX0202"}}},
        // Nor is what is done to that owner after the store.
        {.text = "fn f(edit w: ViewMut<View<u8>>, take b: Vec<u8>) {\n    w[0] = b[..]\n"
                 "    _ = consume_len(take b)\n}\n",
         .found = {{.line = 2, .at = "w[0] = b[..]", .code = "NX0202"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, take b: Vec<u8>) -> usize {\n"
                 "    w[0] = b[..]\n    b.clear()\n    return w[0].len\n}\n",
         .found = {{.line = 2, .at = "w[0] = b[..]", .code = "NX0202"}}},
        // Another binding that has the view is refused for itself.
        {.text = "fn f(edit w: ViewMut<View<u8>>, p: Vec<u8>) {\n    var v: View<u8> = p\n    {\n"
                 "        let tmp: [u8; 1] = [1]\n        w[0] = tmp[..]\n        v = tmp[..]\n"
                 "    }\n    _ = v.len\n}\n",
         .found = {{.line = 5, .at = "w[0] = tmp[..]", .code = "NX0202"},
                   {.line = 8, .at = "v.len", .code = "NX0202"}}},
    });
}

TEST(OwnershipLoans, AViewOfSeveralOwnersKeepsAllOfThem) {
    expect_rejected({
        // What is made of the view, or holds it, has them too, and outlives it.
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<usize>) -> usize {\n"
                 "    let both = match o { .some(_) => p[..], .none => q[..] }\n"
                 "    let a = both[1..]\n    p.clear()\n    q.clear()\n    return a.len\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"},
                   {.line = 5, .at = "q.clear", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>, flag: bool) {\n"
                 "    var both = p[..]\n    if flag {\n        both = q[..]\n    }\n"
                 "    let held: Option<View<u8>> = .some(both)\n    p.clear()\n    q.clear()\n"
                 "    _ = held\n}\n",
         .found = {{.line = 7, .at = "p.clear", .code = "NX0201"},
                   {.line = 8, .at = "q.clear", .code = "NX0201"}}},
        // _ = is a use of what it holds.
        {.text = "fn f(edit p: Vec<u8>, q: Vec<u8>, o: Option<usize>) {\n"
                 "    let both = match o { .some(_) => p[..], .none => q[..] }\n"
                 "    p.clear()\n    _ = both\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        // An assignment on one of two ways adds an owner and releases none.
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>, flag: bool) -> usize {\n"
                 "    var both = p[..]\n    q.clear()\n    if flag {\n        both = q[..]\n    }\n"
                 "    p.clear()\n    q.clear()\n    return both.len\n}\n",
         .found = {{.line = 7, .at = "p.clear", .code = "NX0201"},
                   {.line = 8, .at = "q.clear", .code = "NX0201"}}},
        {.text = "fn f(p: Vec<u8>, edit q: Vec<u8>, flag: bool) -> usize {\n"
                 "    var both = p[..]\n    if flag {\n        both = q[..]\n    }\n"
                 "    q.clear()\n    return both.len\n}\n",
         .found = {{.line = 6, .at = "q.clear", .code = "NX0201"}}},
        // So does one that an earlier pass made.
        {.text = "fn f(p: Vec<u8>, edit q: Vec<u8>, n: usize, flag: bool) -> usize {\n"
                 "    var both = p[..]\n    for _ in 0..n {\n        q.clear()\n        if flag {\n"
                 "            both = q[..]\n        }\n    }\n    return both.len\n}\n",
         .found = {{.line = 4, .at = "q.clear", .code = "NX0201"}}},
    });
    expect_clean({
        "fn f(p: Vec<u8>, edit q: Vec<u8>, flag: bool) -> usize {\n"
        "    var both = p[..]\n    if flag {\n        q.clear()\n        both = q[..]\n    }\n"
        "    return both.len\n}\n",
        "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<usize>) -> usize {\n"
        "    let both = match o { .some(_) => p[..], .none => q[..] }\n    let n = both.len\n"
        "    p.clear()\n    q.clear()\n    return n\n}\n",
        // An assignment is no use of the view.
        "fn f(edit p: Vec<u8>, q: Vec<u8>) {\n    var both = p[..]\n    p.clear()\n"
        "    both = q[..]\n}\n",
    });
}

TEST(OwnershipLoans, AReadOfAnOwnerWhileAViewMutIsLive) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n    _ = peek_len(p)\n"
                 "    w[0] = 1\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0209"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n    w[p.len - 1] = 1\n}\n",
         .found = {{.line = 3, .at = "p.len", .code = "NX0209"}}},
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    let w: ViewMut<u8> = p[1..]\n"
                 "    let v: View<u8> = p\n    w[0] = 1\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0209"}}},
        // It waits in an operand, or is held by the binding that it was moved to.
        {.text = "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n"
                 "    fill_n(w, peek_len(p))\n    let x = w\n    _ = p[0]\n    x[0] = 1\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0209"},
                   {.line = 5, .at = "p", .code = "NX0209"}}},
        // An edit is that of any view.
        {.text = "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n    p.clear()\n"
                 "    w[0] = 1\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        // A ViewMut through another one is of what both view.
        {.text =
             "fn f(edit p: Vec<Vec<u8>>) {\n    let w: ViewMut<Vec<u8>> = p\n"
             "    let x: ViewMut<u8> = w[0]\n    w[1].clear()\n    _ = p.len\n    x[0] = 1\n}\n",
         .found = {{.line = 4, .at = "w[1]", .code = "NX0201"},
                   {.line = 5, .at = "p.len", .code = "NX0209"}}},
        // The old value that a compound assignment reads is part of its one access.
        {.text = "struct Count { n: usize, b: Vec<u8> }\nfn f(edit c: Count) {\n"
                 "    let w: ViewMut<u8> = c.b\n    c.n += 1\n    w[0] = 1\n}\n",
         .found = {{.line = 4, .at = "c.n += 1", .code = "NX0201"}}},
    });
    expect_clean({
        "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n    w[0] = 1\n"
        "    fill_n(w, w.len)\n    _ = peek_len(p)\n}\n",
        // A view that a call forms for an edit parameter is no binding.
        "fn f(edit p: Vec<u8>) {\n    fill_n(p, p.len)\n    fill_n(p[1..], peek_len(p))\n}\n",
        // Only one of the arms is taken, so p is not edited under w.
        "fn f(edit p: Vec<u8>, o: Option<usize>) {\n    let w: ViewMut<u8> = p\n"
        "    let x: ViewMut<u8> = match o { .some(_) => p, .none => w }\n    x[0] = 1\n}\n",
        // What is read from it does not stay exclusive.
        "fn f(edit p: Vec<Vec<u8>>) -> usize {\n    let w: ViewMut<Vec<u8>> = p\n"
        "    let v: View<u8> = w[0]\n    return p.len + v.len\n}\n",
    });
}

// A range of a ViewMut is one, so it borrows the binding to edit, whatever is done with the range.
TEST(OwnershipLoans, WhatIsReadThroughARangeOfAViewMutReadsItsBinding) {
    constexpr std::string_view kProgram{
        "fn fill(edit w: ViewMut<Vec<u8>>) {{ }}\n"
        "fn f(edit p: Vec<Vec<u8>>) {{\n    let w: ViewMut<Vec<u8>> = p\n"
        "    let x: ViewMut<u8> = w[0]\n    {}\n    x[0] = 1\n}}\n"};
    for (const std::string_view statement :
         {"_ = w[1..].len", "_ = w[1..][0].len", "_ = w[1..][0][0]", "read_n(w[1..][0], 1)"}) {
        EXPECT_EQ(found_in(std::format(kProgram, statement)),
                  (Founds{{.line = 5, .at = "w", .code = "NX0209"}}))
            << statement;
    }
    for (const auto& [statement, at] :
         {std::pair{"fill(w[1..])", "w[1..]"}, std::pair{"w[1..][0].clear()", "w[1..][0]"},
          std::pair{"put(w[1..][0][0], 1)", "w[1..][0][0]"}}) {
        EXPECT_EQ(found_in(std::format(kProgram, statement)),
                  (Founds{{.line = 5, .at = at, .code = "NX0201"}}))
            << statement;
    }
    expect_rejected({
        {.text = "fn f(edit p: Vec<Vec<u8>>) -> usize {\n"
                 "    let w: ViewMut<Vec<u8>> = p\n    let x: ViewMut<u8> = w[0]\n"
                 "    let v: View<u8> = w[0..][0][0..]\n    x[0] = 1\n    return v.len\n}\n",
         .found = {{.line = 4, .at = "w", .code = "NX0209"}}},
        {.text = "fn f(edit p: Vec<Vec<Vec<u8>>>) -> usize {\n"
                 "    let w: ViewMut<Vec<Vec<u8>>> = p\n"
                 "    let x: ViewMut<Vec<u8>> = w[0]\n    let v: View<u8> = w[0..][0][0]\n"
                 "    x[0].clear()\n    return v.len\n}\n",
         .found = {{.line = 4, .at = "w", .code = "NX0209"}}},
    });
    expect_clean({
        "fn fill(edit w: ViewMut<Vec<u8>>) { }\nfn f(edit p: Vec<Vec<u8>>) {\n"
        "    let w: ViewMut<Vec<u8>> = p\n    let x: ViewMut<u8> = w[0]\n    x[0] = 1\n"
        "    fill(w[1..])\n    _ = w[1..].len\n    w[1..][0].clear()\n}\n",
        "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n    w[1..][0] = 1\n"
        "    fill_n(w[1..], w[1..].len)\n}\n",
    });
}

TEST(OwnershipLoans, TheBodyOfACalleeDoesNotChangeTheReport) {
    for (const std::string_view body : {"{ }", "{ p.clear() }"}) {
        EXPECT_EQ(found_in(std::format("fn callee(edit p: Vec<u8>) {}\n"
                                       "fn f(edit p: Vec<u8>) -> usize {{\n"
                                       "    let v: View<u8> = p\n    callee(p)\n"
                                       "    return v.len\n}}\n",
                                       body)),
                  (Founds{{.line = 4, .at = "p", .code = "NX0201"}}))
            << body;
    }
}

// A range of an owner that is reached through a view is a view of what that one views.
TEST(OwnershipLoans, ARangeThroughAViewIsOfTheSameOwner) {
    for (const std::string_view views :
         {"let vs: View<Vec<u8>> = p\n    let v = vs[0][1..]",
          "let vs: ViewMut<Vec<u8>> = p\n    let v = vs[0][1..]",
          "let vs: View<Vec<u8>> = p\n    let v = vs[..1][0][1..]"}) {
        EXPECT_EQ(found_in(std::format("fn f(edit p: Vec<Vec<u8>>) -> usize {{\n    {}\n"
                                       "    p.clear()\n    return v.len\n}}\n",
                                       views)),
                  (Founds{{.line = 4, .at = "p.clear", .code = "NX0201"}}))
            << views;
    }
    expect_rejected({{.text = "fn f(edit p: Vec<Vec<Vec<u8>>>) -> usize {\n"
                              "    let vs: View<Vec<Vec<u8>>> = p\n    let v: View<u8> = vs[0][0]\n"
                              "    p.clear()\n    return v.len\n}\n",
                      .found = {{.line = 4, .at = "p.clear", .code = "NX0201"}}}});
}

// ----- Views that outlive what they view -----

TEST(OwnershipLoans, AReturnedViewOutlivesWhatTheFunctionOwns) {
    expect_rejected({
        {.text = "fn f() -> View<u8> {\n    let local: [u8; 3] = [1, 2, 3]\n"
                 "    return local[..2]\n}\n",
         .found = {{.line = 3, .at = "return local[..2]", .code = "NX0202"}}},
        {.text = "fn f(take p: Vec<u8>) -> View<u8> {\n    return p\n}\n",
         .found = {{.line = 2, .at = "return p", .code = "NX0202"}}},
        {.text = "fn f(take p: Vec<u8>) -> View<u8> => p[1..]\n",
         .found = {{.line = 1, .at = "p[1..]", .code = "NX0202"}}},
        {.text = "struct Frame {\n    bytes: Vec<u8>,\n    take fn tail() -> View<u8> {\n"
                 "        return bytes[1..]\n    }\n}\n",
         .found = {{.line = 4, .at = "return bytes[1..]", .code = "NX0202"}}},
        // One of the ways to the return is enough, and the value may hold the view inside.
        {.text =
             "fn f(input: View<u8>, flag: bool) -> View<u8> {\n    let local: [u8; 1] = [0]\n"
             "    var v = input\n    if flag {\n        v = local[..]\n    }\n    return v\n}\n",
         .found = {{.line = 7, .at = "return v", .code = "NX0202"}}},
        {.text = "fn f(input: View<u8>) -> View<u8> {\n    let local: [u8; 1] = [0]\n"
                 "    return payload(input) catch local[..]\n}\n",
         .found = {{.line = 3, .at = "return payload(input) catch local[..]", .code = "NX0202"}}},
        {.text = "fn f() -> Option<View<u8>> {\n    let local: [u8; 1] = [0]\n"
                 "    return .some(local[..])\n}\n",
         .found = {{.line = 3, .at = "return .some(local[..])", .code = "NX0202"}}},
        // Temporaries, also one that a match gives.
        {.text = "fn f(n: u8) -> View<u8> {\n    return [n]\n}\n",
         .found = {{.line = 2, .at = "return [n]", .code = "NX0202"}}},
        {.text = "fn f(take p: Vec<u8>, take q: Vec<u8>, o: Option<usize>) -> View<u8> {\n"
                 "    return (match o { .some(_) => pass(take p), .none => q })[..1]\n}\n",
         .found = {{.line = 2,
                    .at = "return (match o { .some(_) => pass(take p), .none => q })[..1]",
                    .code = "NX0202"}}},
        // Each return is one.
        {.text = "fn f(take p: Vec<u8>, flag: bool) -> View<u8> {\n    if flag {\n"
                 "        return p\n    }\n    return p[1..]\n}\n",
         .found = {{.line = 3, .at = "return p", .code = "NX0202"},
                   {.line = 5, .at = "return p[1..]", .code = "NX0202"}}},
    });
    expect_clean({
        Text{"const unit: str = \"ms\"\nfn f(flag: bool) -> str {\n    if flag {\n"
             "        return unit\n    }\n    return \"s\"\n}\n"},
        Text{"fn f(input: View<u8>) -> View<u8> {\n    if input.len == 0 {\n        return []\n"
             "    }\n    let v = input[..1]\n    return v\n}\n"},
        "fn f(p: Vec<u8>) -> View<u8> {\n    return p[1..]\n}\n",
        "fn f(edit p: Vec<u8>) -> ViewMut<u8> {\n    let w: ViewMut<u8> = p\n    return w\n}\n",
        Text{"fn f(input: View<u8>) -> View<u8> throws(E) {\n    let body = input[1..]\n"
             "    return payload(body)?\n}\n"},
        // It has another view when it is returned.
        Text{"fn f(input: Vec<u8>) -> View<u8> {\n    let local: [u8; 1] = [0]\n"
             "    var v: View<u8> = local[..]\n    let n = v.len\n    v = input[..n]\n"
             "    return v\n}\n"},
        // The binding of a ViewMut is no owner.
        Text{"fn f(edit p: Vec<Vec<u8>>) -> View<u8> {\n    let w: ViewMut<Vec<u8>> = p\n"
             "    let v: View<u8> = w[0]\n    return v\n}\n"},
        Text{"fn f(edit p: Vec<Vec<u8>>) -> View<u8> {\n    let w: ViewMut<Vec<u8>> = p\n"
             "    return w[0][1..]\n}\n"},
        // What is measured goes nowhere.
        "fn f(take p: Vec<u8>) -> usize {\n    return p[1..].len\n}\n",
    });
}

// ----- The origin of a returned view -----

// Two views, of which the first is the origin, and each other way that data is lent.
TEST(OwnershipLoans, AReturnedViewOfAnotherParameterIsRefused) {
    expect_rejected({
        {.text = "fn f(a: View<u8>, b: View<u8>) -> View<u8> from a {\n    return b\n}\n",
         .found = {{.line = 2, .at = "return b", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, b: View<u8>) -> View<u8> from b => a[1..]\n",
         .found = {{.line = 1, .at = "a[1..]", .code = "NX0205"}}},
        {.text = "fn f(a: str, b: str) -> str from a {\n    return b\n}\n",
         .found = {{.line = 2, .at = "return b", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, edit b: Vec<u8>) -> View<u8> from a {\n"
                 "    return b[..1]\n}\n",
         .found = {{.line = 2, .at = "return b[..1]", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, b: [u8; 2]) -> View<u8> from a {\n    return b\n}\n",
         .found = {{.line = 2, .at = "return b", .code = "NX0205"}}},
        // Exclusive views, whose elements may be views or owners.
        {.text = "fn f(edit a: ViewMut<u8>, edit b: Vec<u8>) -> ViewMut<u8> from a {\n"
                 "    let w: ViewMut<u8> = b\n    return w\n}\n",
         .found = {{.line = 3, .at = "return w", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, edit w: ViewMut<View<u8>>) -> View<u8> from a {\n"
                 "    return w[0]\n}\n",
         .found = {{.line = 2, .at = "return w[0]", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, edit w: ViewMut<Vec<u8>>) -> View<u8> from a {\n"
                 "    return w[0][1..]\n}\n",
         .found = {{.line = 2, .at = "return w[0][1..]", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, b: View<Vec<Vec<u8>>>) -> View<u8> from a {\n"
                 "    let v: View<u8> = b[0][0]\n    return v\n}\n",
         .found = {{.line = 3, .at = "return v", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, b: View<Pair>) -> View<u8> from a {\n"
                 "    return b[0].first[..1]\n}\n",
         .found = {{.line = 2, .at = "return b[0].first[..1]", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, b: View<View<u8>>) -> View<View<u8>> from b {\n"
                 "    return b[1..]\n}\n"
                 "fn deep(a: View<View<u8>>, b: View<View<View<u8>>>) -> View<u8> from a {\n"
                 "    return b[0][0]\n}\n",
         .found = {{.line = 5, .at = "return b[0][0]", .code = "NX0205"}}},
    });
    expect_clean({
        "fn f(a: View<u8>, b: View<u8>) -> View<u8> from a {\n    _ = b.len\n    return a\n}\n",
        "fn f(a: View<u8>, b: View<u8>) -> View<u8> from b => b[1..]\n",
        "fn f(a: View<u8>, edit b: Vec<u8>) -> View<u8> from b {\n    return b[..1]\n}\n",
        Text{"fn f(edit a: ViewMut<u8>, edit b: Vec<u8>) -> ViewMut<u8> from b {\n"
             "    let w: ViewMut<u8> = b\n    return w\n}\n"},
        Text{"fn f(a: View<u8>, edit w: ViewMut<View<u8>>) -> View<u8> from w {\n"
             "    return w[0]\n}\n"},
        Text{"fn f(a: View<u8>, edit w: ViewMut<Vec<u8>>) -> View<u8> from w {\n"
             "    let v: View<u8> = w[0]\n    return v[1..]\n}\n"},
        Text{"fn f(a: View<u8>, b: View<Vec<Vec<u8>>>) -> View<u8> from b {\n"
             "    let v: View<u8> = b[0][0]\n    return v\n}\n"},
    });
}

TEST(OwnershipLoans, AReturnedViewKeepsItsOriginOnEveryWay) {
    struct Body {
        std::string_view text;
        std::int64_t line{};
        std::string_view at;
    };

    // Each gives the view `X` to what it returns, on one of the ways at least.
    const std::vector<Body> bodies{
        {.text = "    let v = X\n    return v[1..]\n", .line = 2, .at = "return v[1..]"},
        {.text = "    var v = a\n    if flag {\n        v = X\n    }\n    return v\n",
         .line = 5,
         .at = "return v"},
        {.text = "    var v = X\n    if flag {\n        v = a\n    }\n    return v\n",
         .line = 5,
         .at = "return v"},
        {.text = "    return match o { .some(_) => a, .none => X }\n",
         .line = 1,
         .at = "return match o { .some(_) => a, .none => X }"},
        {.text = "    let v = match o { .some(_) => X, .none => a }\n    return v\n",
         .line = 2,
         .at = "return v"},
        {.text = "    return payload(a) catch X\n", .line = 1, .at = "return payload(a) catch X"},
        {.text = "    let h: Option<View<u8>> = .some(X)\n"
                 "    return match h { .some(v) => v, .none => a }\n",
         .line = 2,
         .at = "return match h { .some(v) => v, .none => a }"},
        {.text = "    var v = a\n    var next = a\n    for _ in 0..n {\n        v = next\n"
                 "        next = X\n    }\n    return v\n",
         .line = 7,
         .at = "return v"},
        // The first return of two.
        {.text = "    if flag {\n        return X\n    }\n    return a\n",
         .line = 2,
         .at = "return X"},
    };
    for (const auto& [text, line, at] : bodies) {
        for (const std::string_view view : {"b", "p[..]", "s.first[..]"}) {
            const auto filled = [view](std::string_view with) {
                std::string made{with};
                for (std::size_t found = made.find('X'); found != std::string::npos;
                     found = made.find('X')) {
                    made.replace(found, 1, view);
                }
                return made;
            };
            const auto program = [&](std::string_view origin) {
                return std::format("fn f(a: View<u8>, b: View<u8>, p: Vec<u8>, s: Pair,"
                                   " o: Option<u8>, flag: bool, n: usize) -> View<u8> from {} {{\n"
                                   "{}}}\n",
                                   origin, filled(text));
            };
            EXPECT_EQ(found_in(program("a")),
                      (Founds{{.line = line + 1, .at = filled(at), .code = "NX0205"}}))
                << program("a");
        }
        std::string same{text};
        std::ranges::replace(same, 'X', 'a');
        EXPECT_EQ(found_in(std::format("fn f(a: View<u8>, b: View<u8>, o: Option<u8>, flag: bool,"
                                       " n: usize) -> View<u8> from a {{\n{}}}\n",
                                       same)),
                  Founds{})
            << same;
    }
}

TEST(OwnershipLoans, AViewThatWasReplacedIsNotReturned) {
    expect_clean({
        Text{"fn f(a: View<u8>, b: View<u8>) -> View<u8> from a {\n    var v = b\n"
             "    let n = v.len\n    v = a[..n]\n    return v\n}\n"},
        Text{"fn f(a: View<u8>, b: View<u8>) -> View<u8> from a throws(E) {\n"
             "    if b.len == 0 {\n        throw .bad\n    }\n    let v = b\n"
             "    if v.len == 1 {\n        return a[1..]\n    }\n    return a\n}\n"},
    });
}

TEST(OwnershipLoans, AViewThatAValueHoldsIsReturnedWithIt) {
    expect_rejected({
        {.text = "fn f(a: View<u8>, b: View<u8>) -> Option<View<u8>> from a {\n"
                 "    if a.len == 0 {\n        return .none\n    }\n    return .some(b)\n}\n",
         .found = {{.line = 5, .at = "return .some(b)", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, o: Option<View<u8>>) -> Option<View<u8>> from a {\n"
                 "    return o\n}\n",
         .found = {{.line = 2, .at = "return o", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, o: Option<View<u8>>) -> View<u8> from a {\n"
                 "    return match o { .some(v) => v, .none => a }\n}\n",
         .found =
             {{.line = 2, .at = "return match o { .some(v) => v, .none => a }", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, o: View<Option<Option<View<u8>>>>) -> View<u8> from a {\n"
                 "    return match o[0] { .some(.some(v)) => v, _ => a }\n}\n",
         .found = {{.line = 2,
                    .at = "return match o[0] { .some(.some(v)) => v, _ => a }",
                    .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, r: Result<View<u8>, E>) -> View<u8> from a {\n"
                 "    return r catch a\n}\n",
         .found = {{.line = 2, .at = "return r catch a", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, r: Result<View<u8>, E>) -> View<u8> from a throws(E) {\n"
                 "    let v = r?\n    return v\n}\n",
         .found = {{.line = 3, .at = "return v", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, b: View<u8>) -> Result<View<u8>, E> from a {\n"
                 "    return .ok(b)\n}\n",
         .found = {{.line = 2, .at = "return .ok(b)", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>, vs: View<View<u8>>) -> View<u8> from a {\n    var last = a\n"
                 "    for i in 0..vs.len {\n        last = vs[i]\n    }\n    return last\n}\n",
         .found = {{.line = 6, .at = "return last", .code = "NX0205"}}},
    });
    expect_clean({
        Text{"fn f(a: View<u8>, o: Option<View<u8>>) -> View<u8> from o {\n"
             "    return match o { .some(v) => v, .none => [] }\n}\n"},
        Text{"fn f(a: View<u8>, r: Result<View<u8>, E>) -> View<u8> from r throws(E) {\n"
             "    let v = r?\n    return v\n}\n"},
        Text{"fn f(a: View<u8>, vs: View<View<u8>>) -> View<u8> from vs {\n"
             "    var last: View<u8> = []\n    for i in 0..vs.len {\n        last = vs[i]\n    }\n"
             "    return last\n}\n"},
    });
}

// A struct is no origin until `from` names it, also where nothing else can be one.
TEST(OwnershipLoans, AStructIsAnOriginOnlyWhereItIsNamed) {
    expect_rejected({
        {.text = "fn f(s: Pair) -> View<u8> {\n    return s.first[..]\n}\n",
         .found = {{.line = 2, .at = "return s.first[..]", .code = "NX0205"}}},
        {.text = "fn f(v: View<u8>, s: Pair) -> View<u8> {\n    return s.first\n}\n",
         .found = {{.line = 2, .at = "return s.first", .code = "NX0205"}}},
        {.text = "struct Two { one: Pair, other: Pair }\n"
                 "fn f(v: View<u8>, edit t: Two) -> ViewMut<u8> from t {\n"
                 "    return t.other.first[1..]\n}\n"
                 "fn one(v: View<u8>, edit t: Two) -> View<u8> {\n"
                 "    let w: ViewMut<u8> = t.other.first\n    return t.one.first[1..]\n}\n",
         .found = {{.line = 7, .at = "return t.one.first[1..]", .code = "NX0205"}}},
    });
    expect_clean({
        "fn f(s: Pair) -> View<u8> from s {\n    return s.first[..]\n}\n",
        "fn f(v: View<u8>, s: Pair) -> View<u8> from s {\n    return s.first\n}\n",
    });
}

TEST(OwnershipLoans, TheReceiverIsAnOriginAsAParameterIs) {
    const auto method = [](std::string_view rest) {
        return std::format("struct Frame {{\n    bytes: Vec<u8>,\n    {}\n}}\n", rest);
    };
    EXPECT_EQ(
        found_in(method("fn f(v: View<u8>) -> View<u8> from self {\n        return v\n    }")),
        (Founds{{.line = 4, .at = "return v", .code = "NX0205"}}));
    EXPECT_EQ(found_in(method("fn f(v: View<u8>, w: View<u8>) -> View<u8> from w {\n"
                              "        return bytes[1..]\n    }")),
              (Founds{{.line = 4, .at = "return bytes[1..]", .code = "NX0205"}}));
    EXPECT_EQ(found_in(method("edit fn f(v: View<u8>, w: View<u8>) -> View<u8> from w {\n"
                              "        return v\n    }")),
              (Founds{{.line = 4, .at = "return v", .code = "NX0205"}}));
    // With no receiver the parameters are counted from the first.
    EXPECT_EQ(found_in(method("static fn f(v: View<u8>, w: View<u8>) -> View<u8> from w {\n"
                              "        return v\n    }")),
              (Founds{{.line = 4, .at = "return v", .code = "NX0205"}}));
    for (const std::string_view rest :
         {"fn f() -> View<u8> => bytes[1..]", "edit fn f() -> ViewMut<u8> => bytes[1..]",
          "fn f(v: View<u8>) -> View<u8> from self => bytes[1..]",
          "fn f(v: View<u8>, w: View<u8>) -> View<u8> from v => v",
          "fn f(v: View<u8>, w: View<u8>) -> View<u8> from w => w",
          "static fn f(v: View<u8>, w: View<u8>) -> View<u8> from w => w"}) {
        EXPECT_EQ(found_in(method(rest)), Founds{}) << rest;
    }
}

TEST(OwnershipLoans, StaticDataIsReturnedUnderEverySignature) {
    for (const std::string_view header :
         {"fn f() -> View<u8>", "fn f(n: u8) -> View<u8>", "fn f(take p: Vec<u8>) -> View<u8>",
          "fn f(a: View<u8>) -> View<u8>", "fn f(s: Pair) -> View<u8>",
          "fn f(a: View<u8>, s: Pair) -> View<u8> from s",
          "fn f(edit a: ViewMut<u8>, b: View<u8>) -> View<u8> from a"}) {
        for (const std::string_view data : {"[1, 2]", "[]", "k", "k[1..]"}) {
            const std::string program =
                std::format("const k: [u8; 2] = [1, 2]\n{} {{\n    return {}\n}}\n", header, data);
            EXPECT_EQ(found_in(program), Founds{}) << program;
        }
    }
}

// Every return of a `from static` function is static data, however the view comes (ADR 0038).
TEST(OwnershipLoans, FromStaticReturnsStaticDataOnly) {
    expect_clean({
        Text{"const k: [u8; 2] = [1, 2]\nfn f(a: View<u8>) -> View<u8> from static {\n"
             "    if a.len == 0 {\n        return k[1..]\n    }\n    return [1]\n}\n"},
        Text{"fn s() -> str from static => \"s\"\nfn f(a: str) -> str from static => s()\n"},
    });
    expect_rejected({
        {.text = "fn f(a: View<u8>) -> View<u8> from static {\n    return a\n}\n",
         .found = {{.line = 2, .at = "return a", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>) -> View<u8> from static {\n    return head(a)\n}\n",
         .found = {{.line = 2, .at = "return head(a)", .code = "NX0205"}}},
        {.text = "fn f(s: Pair) -> View<u8> from static {\n    return s.first\n}\n",
         .found = {{.line = 2, .at = "return s.first", .code = "NX0205"}}},
        {.text = "fn f(a: View<View<u8>>) -> View<u8> from static {\n    return a[0]\n}\n",
         .found = {{.line = 2, .at = "return a[0]", .code = "NX0205"}}},
        {.text = "fn f(a: View<u8>) -> Option<View<u8>> from static {\n    return .some(a)\n}\n",
         .found = {{.line = 2, .at = "return .some(a)", .code = "NX0205"}}},
        {.text = "fn f<T: Bytes>(t: T) -> View<u8> from static {\n    return t.all()\n}\n",
         .found = {{.line = 2, .at = "return t.all()", .code = "NX0205"}}},
        {.text = "struct F {\n    b: Vec<u8>\n    fn f() -> View<u8> from static => b\n}\n",
         .found = {{.line = 3, .at = "b", .code = "NX0205"}}},
        {.text = "fn f() -> View<u8> from static {\n    let l: [u8; 1] = [1]\n"
                 "    return l[..]\n}\n",
         .found = {{.line = 3, .at = "return l[..]", .code = "NX0202"}}},
        {.text = "fn f(take p: Vec<u8>) -> View<u8> from static {\n    return p\n}\n",
         .found = {{.line = 2, .at = "return p", .code = "NX0202"}}},
    });
    // However else the view comes to the return.
    for (const std::string_view body :
         {"return match o {\n        .some(v) => v,\n        .none => [],\n    }",
          "return payload(a) catch []", "return payload(a)?", "return .ok(a)"}) {
        const std::string_view result = body.contains(".ok(") ? "Result<View<u8>, E>" : "View<u8>";
        const std::string program = std::format(
            "fn f(a: View<u8>, o: Option<View<u8>>) -> {} from static{} {{\n    {}\n}}\n", result,
            body.ends_with(")?") ? " throws(E)" : "", body);
        const Founds found = found_in(program);
        ASSERT_EQ(found.size(), 1U) << program;
        EXPECT_EQ(found.front().code, "NX0205") << program;
    }
    const Saids said = all_said(check("fn f(a: View<u8>) -> View<u8> from static {\n"
                                      "    return a\n}\n"));
    ASSERT_FALSE(said.empty());
    EXPECT_EQ(said.front().message, "the result holds a view of `a`, but its origin is `static`");
}

// The result of a call borrows none of its arguments, the receiver neither.
TEST(OwnershipLoans, TheResultOfAFromStaticCallBorrowsNothing) {
    expect_clean({
        Text{"fn s(a: View<u8>) -> View<u8> from static => []\n"
             "fn f(edit b: Vec<u8>) -> usize {\n    let v = s(b)\n    resize(b, 1)\n"
             "    return v.len\n}\n"},
        Text{"fn s(a: View<u8>) -> View<u8> from static => []\n"
             "fn f() -> View<u8> {\n    let l: [u8; 1] = [1]\n    return s(l)\n}\n"},
        Text{"struct F {\n    b: Vec<u8>\n    fn kind() -> str from static => \"f\"\n}\n"
             "fn eat(take x: F) { }\n"
             "fn f(take x: F) -> usize {\n    let v = x.kind()\n    eat(take x)\n"
             "    return v.len\n}\n"},
        Text{"interface K { fn kind(a: View<u8>) -> View<u8> from static }\n"
             "fn f<T: K>(t: T, edit b: Vec<u8>) -> usize {\n    let v = t.kind(b)\n"
             "    resize(b, 1)\n    return v.len\n}\n"},
    });
    // What the call may have stored is still held, whatever its result borrows.
    expect_rejected({
        {.text = "fn note(edit w: ViewMut<View<u8>>, v: View<u8>) -> str from static {\n"
                 "    w[0] = v\n    return \"ok\"\n}\n"
                 "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n"
                 "    let s = note(w, p[..])\n    resize(p, 1)\n}\n",
         .found = {{.line = 7, .at = "p", .code = "NX0201"}}},
    });
}

// What is stored through the origin is the origin's from then on, and nothing else is.
TEST(OwnershipLoans, AViewStoredInTheOriginIsReturnedFromIt) {
    expect_clean({
        Text{"fn f(edit w: ViewMut<View<u8>>, v: View<u8>) -> View<u8> from w {\n    w[0] = v\n"
             "    return w[0]\n}\n"},
        Text{"fn f(edit w: ViewMut<View<u8>>, p: Vec<u8>, flag: bool) -> View<u8> from w"
             " {\n    if flag {\n        w[0] = p[..]\n    }\n    return w[1]\n}\n"},
    });
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<View<u8>>, v: View<u8>) -> View<u8> from w {\n"
                 "    w[0] = v\n    return v\n}\n",
         .found = {{.line = 3, .at = "return v", .code = "NX0205"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, v: View<u8>) -> View<u8> from v {\n"
                 "    w[0] = v\n    return w[0]\n}\n",
         .found = {{.line = 3, .at = "return w[0]", .code = "NX0205"}}},
    });
}

// A return that may give what ends with the function is NX0202 alone, wherever that is reported.
TEST(OwnershipLoans, WhatEndsWithTheFunctionComesBeforeAnotherOrigin) {
    expect_rejected({
        {.text = "fn f(a: View<u8>, b: View<u8>, flag: bool) -> View<u8> from a {\n"
                 "    let local: [u8; 1] = [0]\n    var v = b\n    if flag {\n"
                 "        v = local[..]\n    }\n    return v\n}\n",
         .found = {{.line = 7, .at = "return v", .code = "NX0202"}}},
        {.text = "fn f(a: View<u8>, b: View<u8>, take p: Vec<u8>) -> View<u8> from a {\n"
                 "    if a.len == 0 {\n        return p\n    }\n    return b\n}\n",
         .found = {{.line = 3, .at = "return p", .code = "NX0202"},
                   {.line = 5, .at = "return b", .code = "NX0205"}}},
        // The owner ends with its block, and the view of it is used before the return.
        {.text = "fn f(a: View<u8>, b: View<u8>, flag: bool) -> View<u8> from a {\n    var v = b\n"
                 "    if flag {\n        let x: [u8; 1] = [0]\n        v = x[..]\n    }\n"
                 "    _ = v.len\n    return v\n}\n",
         .found = {{.line = 7, .at = "v.len", .code = "NX0202"}}},
        // Nothing can lend here.
        {.text = "fn f(n: u8, take p: Vec<u8>) -> View<u8> {\n    return p[1..]\n}\n",
         .found = {{.line = 2, .at = "return p[1..]", .code = "NX0202"}}},
    });
}

// What is refused for itself, is not mutable, was moved or is in the way of an edit comes first
// where the access is one, and another access of the return has its own report.
TEST(OwnershipLoans, AnotherOriginHasItsPlaceAmongTheReportsOfOneAccess) {
    expect_rejected({
        {.text = "fn f(edit a: ViewMut<u8>, edit b: ViewMut<u8>) -> ViewMut<u8> from a {\n"
                 "    return b\n}\n",
         .found = {{.line = 2, .at = "b", .code = "NX0211"}}},
        {.text = "fn f(edit a: ViewMut<u8>, b: Vec<u8>) -> ViewMut<u8> from a {\n"
                 "    return b\n}\n",
         .found = {{.line = 2, .at = "b", .code = "NX0207"}}},
        {.text = "fn f(edit a: Vec<u8>, edit b: Vec<u8>) -> ViewMut<u8> from a {\n"
                 "    let w: ViewMut<u8> = b\n    let x = w\n    _ = x.len\n    return w\n}\n",
         .found = {{.line = 5, .at = "w", .code = "NX0203"}}},
        // The caller is left with a view of what is edited, and with one that lets it read.
        {.text = "fn f(edit a: Vec<u8>, edit b: Vec<u8>, edit h: ViewMut<View<u8>>)"
                 " -> ViewMut<u8> from a {\n    h[0] = b[..]\n    return b\n}\n",
         .found = {{.line = 3, .at = "b", .code = "NX0201"}}},
        {.text = "fn f(a: View<u8>, edit b: Vec<u8>, edit h: ViewMut<ViewMut<u8>>)"
                 " -> View<u8> from a {\n    let w: ViewMut<u8> = b\n    h[0] = w\n    return b\n"
                 "}\n",
         .found = {{.line = 4, .at = "return b", .code = "NX0205"}}},
    });
}

TEST(OwnershipLoans, AViewOfANamedConstantOutlivesEveryLocal) {
    expect_clean({
        "const k: [u8; 2] = [1, 2]\nfn f() -> View<u8> {\n    return k[1..]\n}\n",
        "const k: [u8; 2] = [1, 2]\nfn f() -> View<u8> {\n    return k\n}\n",
        "const k: [u8; 2] = [1, 2]\nfn f() -> usize {\n    let v = k[..1]\n    return v.len\n}\n",
        Text{"const k: [u8; 2] = [1, 2]\nfn f() -> View<u8> {\n    let v: View<u8> = k\n"
             "    return v\n}\n"},
        // A local constant, also after its block.
        "fn f() -> View<u8> {\n    const k: [u8; 2] = [1, 2]\n    return k[1..]\n}\n",
        Text{"fn f(input: View<u8>) -> View<u8> {\n    var v = input\n    {\n"
             "        const k: [u8; 2] = [1, 2]\n        v = k[..]\n    }\n    return v\n}\n"},
        // An array inside another constant.
        Text{"const k: [[u8; 2]; 2] = [[1, 2], [3, 4]]\nfn f() -> View<u8> {\n"
             "    return k[1]\n}\n"},
        Text{"const k: [[u8; 2]; 2] = [[1, 2], [3, 4]]\nfn f() -> View<u8> {\n"
             "    return k[1][1..]\n}\n"},
        Text{"const k: [[[u8; 2]; 2]; 2] = [[[1, 2], [3, 4]], [[5, 6], [7, 8]]]\n"
             "fn f() -> View<u8> {\n    return k[1][0][1..]\n}\n"},
        // A field of a constant.
        Text{"struct Table { bytes: [u8; 2] }\nconst t = Table { bytes: [1, 2] }\n"
             "fn f() -> View<u8> {\n    return t.bytes\n}\n"},
        Text{"struct Table { bytes: [u8; 2] }\nconst t = Table { bytes: [1, 2] }\n"
             "fn f() -> View<u8> {\n    return t.bytes[1..]\n}\n"},
        Text{"struct Table { rows: [[u8; 2]; 2] }\nconst t = Table { rows: [[1, 2], [3, 4]] }\n"
             "fn f() -> View<u8> {\n    return t.rows[1][1..]\n}\n"},
        // A fallback.
        Text{"const k: [u8; 2] = [1, 2]\nfn f(input: View<u8>) -> View<u8> {\n"
             "    return payload(input) catch k[..]\n}\n"},
        Text{"const k: [u8; 2] = [1, 2]\nfn f(input: View<u8>) -> View<u8> {\n"
             "    let v = payload(input) catch |_e| k\n    return v\n}\n"},
        Text{"const k: [u8; 2] = [1, 2]\nfn f(o: Option<usize>, input: View<u8>) -> View<u8> {\n"
             "    return match o { .some(_) => k[..], .none => input }\n}\n"},
    });
    // A copy of a constant is a local of its own.
    expect_rejected({
        {.text = "const k: [u8; 2] = [1, 2]\nfn f() -> View<u8> {\n    let a = k\n"
                 "    return a[..]\n}\n",
         .found = {{.line = 4, .at = "return a[..]", .code = "NX0202"}}},
    });
}

TEST(OwnershipLoans, AViewOfATemporaryIsNotBoundOrAssigned) {
    expect_rejected({
        // Its uses are not reported again.
        {.text = "fn f(take b: Vec<u8>) -> usize {\n    let v = pass(take b)[..1]\n    let u = v\n"
                 "    return u.len + v.len\n}\n",
         .found = {{.line = 2, .at = "let v = pass(take b)[..1]", .code = "NX0202"}}},
        {.text =
             "fn f(take b: Vec<u8>) -> View<u8> {\n    let v = pass(take b)[..1]\n    let u = v\n"
             "    return u\n}\n",
         .found = {{.line = 2, .at = "let v = pass(take b)[..1]", .code = "NX0202"}}},
        {.text = "fn f(take b: Vec<u8>) -> usize {\n    var v: View<u8> = [1]\n"
                 "    v = pass(take b)[..]\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "v = pass(take b)[..]", .code = "NX0202"}}},
        // It holds what it holds of another owner.
        {.text = "fn f(take b: Vec<u8>, o: Option<usize>) -> View<u8> {\n"
                 "    let local: [u8; 1] = [0]\n"
                 "    let v = match o { .some(_) => pass(take b)[..1], .none => local[..] }\n"
                 "    return v\n}\n",
         .found = {{.line = 3,
                    .at = "let v = match o { .some(_) => pass(take b)[..1], .none => local[..] }",
                    .code = "NX0202"},
                   {.line = 4, .at = "return v", .code = "NX0202"}}},
        {.text = "fn f(n: u8) -> usize {\n    let v: View<u8> = [n]\n    return v.len\n}\n",
         .found = {{.line = 2, .at = "let v: View<u8> = [n]", .code = "NX0202"}}},
        // Inside an Option.
        {.text = "fn f(take b: Vec<u8>, p: Vec<u8>) {\n"
                 "    var o: Option<View<u8>> = .some(p[..])\n    o = .some(pass(take b)[..])\n"
                 "    _ = o\n}\n",
         .found = {{.line = 3, .at = "o = .some(pass(take b)[..])", .code = "NX0202"}}},
        {.text = "fn f(take b: Vec<u8>) {\n    let o: Option<View<u8>> = .some(pass(take b)[..])\n"
                 "    _ = o\n}\n",
         .found = {{.line = 2,
                    .at = "let o: Option<View<u8>> = .some(pass(take b)[..])",
                    .code = "NX0202"}}},
        // The arm may bind it, as that ends before the temporary does; what the match is for not.
        {.text = "fn f(take b: Vec<u8>, p: View<u8>) -> usize {\n"
                 "    let u = match Option.some(pass(take b)[..1]) { .some(v) => v, .none => p }\n"
                 "    return u.len\n}\n",
         .found =
             {{.line = 2,
               .at = "let u = match Option.some(pass(take b)[..1]) { .some(v) => v, .none => p }",
               .code = "NX0202"}}},
        {.text = "fn f(take b: Vec<u8>, p: View<u8>) -> View<u8> {\n"
                 "    match Option.some(pass(take b)[..1]) {\n        .some(v) => { return v }\n"
                 "        .none => { }\n    }\n    return p\n}\n",
         .found = {{.line = 3, .at = "return v", .code = "NX0202"}}},
    });
    expect_clean({
        "fn f(take b: Vec<u8>) -> usize {\n    let n = pass(take b)[..1].len\n"
        "    let s: View<u8> = [1, 2]\n    return n + s.len\n}\n",
        "fn f(take b: Vec<u8>, input: View<u8>, flag: Option<usize>) -> usize {\n"
        "    let n = (match flag { .some(_) => pass(take b)[..1], .none => input }).len\n"
        "    return n\n}\n",
        "fn f(take b: Vec<u8>) {\n    match Option.some(pass(take b)[..1]) {\n"
        "        .some(v) => {\n            let u = v\n            _ = u.len\n        }\n"
        "        .none => { }\n    }\n}\n",
        "fn f(take b: Vec<u8>) {\n    view_n(pass(take b)[..1], 1)\n    _ = \"a\"\n}\n",
    });
}

TEST(OwnershipLoans, AViewIsNotUsedAfterTheBlockOfItsOwner) {
    expect_rejected({
        {.text =
             "fn f(edit p: Vec<u8>) -> usize {\n    var v: View<u8> = p\n    {\n"
             "        let tmp: [u8; 2] = [1, 2]\n        v = tmp[..]\n        _ = v.len\n    }\n"
             "    let n = v.len\n    return n + v.len\n}\n",
         .found = {{.line = 8, .at = "v.len", .code = "NX0202"}}},
        // On the next pass only.
        {.text = "fn f(p: Vec<u8>, n: usize) {\n    var v: View<u8> = p\n    for _ in 0..n {\n"
                 "        _ = v.len\n        let tmp: [u8; 2] = [1, 2]\n        v = tmp[..]\n"
                 "    }\n}\n",
         .found = {{.line = 4, .at = "v.len", .code = "NX0202"}}},
        // The first in the source, of one on each way.
        {.text = "fn f(p: Vec<u8>, flag: bool) {\n    var v: View<u8> = p\n    {\n"
                 "        let tmp: [u8; 2] = [1, 2]\n        v = tmp[..]\n    }\n    if flag {\n"
                 "        v = p[..]\n        _ = v[0]\n    } else {\n        _ = v[1]\n    }\n"
                 "    _ = v.len\n}\n",
         .found = {{.line = 11, .at = "v", .code = "NX0202"}}},
        // The return that uses it is where it is reported, once.
        {.text = "fn f(input: View<u8>) -> View<u8> {\n    var v = input\n    {\n"
                 "        let tmp: [u8; 2] = [1, 2]\n        v = tmp[..]\n    }\n"
                 "    return v[1..]\n}\n",
         .found = {{.line = 7, .at = "return v[1..]", .code = "NX0202"}}},
        // A return of a view that is reported before it, but not one while the owner is there.
        {.text = "fn f(input: View<u8>, flag: bool) -> View<u8> {\n    var v = input\n    {\n"
                 "        let tmp: [u8; 2] = [1, 2]\n        v = tmp[..]\n        if flag {\n"
                 "            return v\n        }\n    }\n    _ = v.len\n    return v\n}\n",
         .found = {{.line = 7, .at = "return v", .code = "NX0202"},
                   {.line = 10, .at = "v.len", .code = "NX0202"}}},
    });
    expect_clean({
        "fn f(p: Vec<u8>) -> usize {\n    var v: View<u8> = p\n    {\n"
        "        let tmp: [u8; 2] = [1, 2]\n        v = tmp[..]\n        _ = v.len\n    }\n"
        "    v = p[1..]\n    return v.len\n}\n",
        "fn f(p: Vec<u8>) -> usize {\n    var v: View<u8> = p\n    {\n"
        "        let u: View<u8> = p\n        v = u[1..]\n    }\n    return v.len\n}\n",
        "fn f(n: usize) {\n    for _ in 0..n {\n        let tmp: [u8; 2] = [1, 2]\n"
        "        let v = tmp[..]\n        _ = v.len\n    }\n}\n",
        // The binding that ends is a ViewMut, and what it views does not.
        "fn f(edit p: Vec<Vec<u8>>) -> usize {\n    var v: View<u8> = [1]\n    {\n"
        "        let w: ViewMut<Vec<u8>> = p\n        v = w[0][1..]\n    }\n"
        "    return v.len\n}\n",
    });
}

// What a catch binds ends with its handler, before the value of the catch is used.
TEST(OwnershipLoans, TheValueOfACatchOutlivesWhatItBinds) {
    constexpr std::string_view kMake{
        "fn mk(take b: Vec<u8>) -> Result<View<u8>, Vec<u8>> { return .err(b) }\n"
        "fn mk_array(n: u8) -> Result<View<u8>, [u8; 1]> { return .err([n]) }\n"
        "fn mk_option(take b: Vec<u8>) -> Result<Option<View<u8>>, Vec<u8>> {"
        " return .err(b) }\n"};

    struct Body {
        std::string_view text;
        std::int64_t line{};
        std::string_view at;
    };

    constexpr std::string_view kVec{"mk(take b) catch |e| e[..1]"};
    for (const auto& [text, line, at] : {
             // What holds it is not reported again, whatever is done with it.
             Body{.text = "    let v = mk(take b) catch |e| e[..1]\n    _ = v.len\n    return v\n",
                  .line = 5,
                  .at = kVec},
             Body{.text = "    var v = input\n    v = mk(take b) catch |e| e[..1]\n    _ = v.len\n"
                          "    return input\n",
                  .line = 6,
                  .at = kVec},
             Body{.text = "    var o: Option<View<u8>> = .some(input)\n"
                          R"(    o = .some(mk(take b) catch |e| e[..1])
    _ = o
    return input
)",
                  .line = 6,
                  .at = kVec},
             Body{.text = "    view_n(mk(take b) catch |e| e[..1], 1)\n    return input\n",
                  .line = 5,
                  .at = kVec},
             Body{.text = "    let v = mk_array(1) catch |e| e[..]\n    _ = v.len\n"
                          "    return input\n",
                  .line = 5,
                  .at = "mk_array(1) catch |e| e[..]"},
             Body{.text = "    let v = mk(take b) catch |e| match Option.some(e[..1]) {"
                          " .some(u) => u, .none => input }\n    _ = v.len\n    return input\n",
                  .line = 5,
                  .at = "mk(take b) catch |e| match Option.some(e[..1]) {"
                        " .some(u) => u, .none => input }"},
             Body{.text = "    let o = mk_option(take b) catch |e| .some(e[..1])\n    _ = o\n"
                          "    return input\n",
                  .line = 5,
                  .at = "mk_option(take b) catch |e| .some(e[..1])"},
             // The return is where it is reported.
             Body{.text = "    return mk(take b) catch |e| e[..1]\n",
                  .line = 5,
                  .at = "return mk(take b) catch |e| e[..1]"},
         }) {
        EXPECT_EQ(
            found_in(std::format("{}fn f(take b: Vec<u8>, input: View<u8>) -> View<u8> {{\n{}}}\n",
                                 kMake, text)),
            (Founds{{.line = line, .at = std::string{at}, .code = "NX0202"}}))
            << text;
    }
    for (
        const std::string_view text :
        {"    let v = mk(take b) catch |e| {\n        let u = e[..1]\n        _ = u.len\n"
         "        return input\n    }\n    return input\n",
         "    let n = mk(take b) catch |e| {\n        view_n(e[..1], 1)\n        return input\n    }\n"
         "    _ = n.len\n    return input\n",
         "    let v = mk(take b) catch |e| input[e.len..]\n    return input[v.len..]\n",
         "    let v = mk(take b) catch |_e| input\n    return v\n"}) {
        const std::string program = std::format(
            "{}fn f(take b: Vec<u8>, input: View<u8>) -> View<u8> {{\n{}}}\n", kMake, text);
        EXPECT_EQ(found_in(program), Founds{}) << text;
    }
    // A pass that uses what the one before it bound reads what ended then.
    EXPECT_EQ(found_in(std::format("{}fn f(n: usize, input: View<u8>) {{\n"
                                   "    var v = input\n    for _ in 0..n {{\n        _ = v.len\n"
                                   "        v = mk_array(1) catch |e| e[..]\n    }}\n}}\n",
                                   kMake)),
              (Founds{{.line = 8, .at = "mk_array(1) catch |e| e[..]", .code = "NX0202"}}));
}

// A match that gives an owner gives a temporary, which no binding holds.
TEST(OwnershipLoans, AViewOfTheOwnerThatAMatchGivesIsOneReport) {
    constexpr std::string_view kOwner{"(match o { .some(_) => p, .none => q })[..1]"};

    struct Body {
        std::string before;
        std::string at;
        std::string after;
    };

    for (const auto& [before, at, after] :
         {Body{.before = "", .at = std::format("let v = {}", kOwner), .after = "return v"},
          Body{.before = "", .at = std::format("let v = {}", kOwner), .after = "_ = v.len"},
          Body{.before = "var v = input",
               .at = std::format("v = {}", kOwner),
               .after = "_ = v.len"}}) {
        EXPECT_EQ(found_in(std::format("fn f(take p: Vec<u8>, take q: Vec<u8>,"
                                       " o: Option<usize>, input: View<u8>) -> View<u8> {{\n"
                                       "    {}\n    {}\n    {}\n    return input\n}}\n",
                                       before, at, after)),
                  (Founds{{.line = 3, .at = at, .code = "NX0202"}}))
            << at << after;
    }
}

// The storage of an element of a view is not the function's, so it outlives every owner here.
TEST(OwnershipLoans, AViewStoredInWhatTheCallerLendsOutlivesTheFunction) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<View<u8>>, n: u8) {\n    let local: [u8; 1] = [n]\n"
                 "    w[0] = local[..]\n}\n",
         .found = {{.line = 3, .at = "w[0] = local[..]", .code = "NX0202"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, take b: Vec<u8>) {\n"
                 "    w[0] = pass(take b)[..]\n}\n",
         .found = {{.line = 2, .at = "w[0] = pass(take b)[..]", .code = "NX0202"}}},
    });
    expect_clean({"fn f(edit w: ViewMut<View<u8>>, p: Vec<u8>, s: View<u8>) {\n"
                  "    w[0] = p[..]\n    w[1] = s\n}\n"});
}

// More owners than one batch has room for: each is told from the others, before and after it.
TEST(OwnershipLoans, ManyOwnersThatEndAreToldApart) {
    constexpr std::size_t kOwners = 150;
    std::string text = "fn f(p: Vec<u8>, take b: Vec<u8>) {\n    var v: View<u8> = p\n";
    Founds expected;
    for (std::size_t at = 0; at < kOwners; ++at) {
        const auto line = static_cast<std::int64_t>(3 + (7 * at));
        const bool rebound = at == 75;
        std::format_to(std::back_inserter(text),
                       "    {{\n        let t{0}: [u8; 1] = [1]\n        v = t{0}[..]\n    }}\n"
                       "    {1}\n    _ = v[{0}]\n    v = {2}\n",
                       at, rebound ? "v = p[..]" : "_ = p.len",
                       at == 100 ? "pass(take b)[..]" : "p[..]");
        if (!rebound) {
            expected.push_back({.line = line + 5, .at = "v", .code = "NX0202"});
        }
        if (at == 100) {
            expected.push_back({.line = line + 6, .at = "v = pass(take b)[..]", .code = "NX0202"});
        }
    }
    text += "}\n";
    EXPECT_EQ(found_in(text, nex::kNoDiagnosticLimit), expected);
}

// It comes after what is refused for itself, what is not mutable, a conflict with a live view and a
// use of what was moved, and before a read under a ViewMut (ADR 0019).
TEST(OwnershipLoans, AnAccessOfAViewThatOutlivesItsOwnerHasOneReport) {
    expect_rejected({
        {.text = "fn f(edit o: Vec<u8>) -> ViewMut<u8> {\n    var q: [u8; 1] = [0]\n"
                 "    let w: ViewMut<u8> = q\n    let x = w\n    return w\n}\n",
         .found = {{.line = 5, .at = "w", .code = "NX0203"}}},
        {.text =
             "fn f(take p: Vec<u8>) -> View<u8> {\n    _ = consume_len(take p)\n    return p\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0203"}}},
        // The owner of the returned view is what was moved.
        {.text = "fn f(take p: Vec<u8>) -> View<u8> {\n    _ = consume_len(take p)\n"
                 "    return p[..1]\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0203"}}},
        {.text = "fn f(take p: Vec<u8>, take q: Vec<u8>) -> View<u8> {\n"
                 "    _ = consume_len(take p)\n    return q[p.len..]\n}\n",
         .found = {{.line = 3, .at = "return q[p.len..]", .code = "NX0202"},
                   {.line = 3, .at = "p.len", .code = "NX0203"}}},
        {.text = "fn f(edit q: Vec<u8>) {\n    var w: ViewMut<u8> = q\n    {\n"
                 "        var tmp: [u8; 2] = [1, 2]\n        let x: ViewMut<u8> = tmp\n"
                 "        w = x\n        let y = w\n    }\n    let z = w\n}\n",
         .found = {{.line = 9, .at = "w", .code = "NX0203"}}},
        {.text = "fn f(edit o: Vec<u8>) -> ViewMut<u8> {\n    var tmp: [u8; 2] = [1, 2]\n"
                 "    let w: ViewMut<u8> = tmp\n    return w[1..]\n}\n",
         .found = {{.line = 4, .at = "w[1..]", .code = "NX0207"}}},
        {.text =
             "fn f(take b: Vec<u8>) {\n    let w: ViewMut<u8> = pass(take b)\n    w[0] = 1\n}\n",
         .found = {{.line = 2, .at = "pass(take b)", .code = "NX0207"}}},
        {.text =
             "fn f(take b: Vec<u8>) {\n    let v: View<u8> = [1]\n    v = pass(take b)[..]\n}\n",
         .found = {{.line = 3, .at = "v = pass(take b)[..]", .code = "NX0207"}}},
        {.text = "fn f(take b: Vec<u8>) {\n    let list = [pass(take b)[..]]\n}\n",
         .found = {{.line = 2, .at = "[pass(take b)[..]]", .code = "NX0208"}}},
    });
    for (const auto& [use, at, code] :
         {std::tuple{"fill(w)", "w", "NX0201"}, std::tuple{"_ = w.len", "w.len", "NX0202"}}) {
        EXPECT_EQ(
            found_in(std::format("fn fill(edit w: ViewMut<Vec<u8>>) {{ }}\n"
                                 "fn f(edit q: Vec<Vec<u8>>, take r: Vec<Vec<u8>>) {{\n"
                                 "    var w: ViewMut<Vec<u8>> = q\n"
                                 "    let x: ViewMut<u8> = w[0]\n    {{\n        var tmp = r\n"
                                 "        let y: ViewMut<Vec<u8>> = tmp\n        w = y\n    }}\n"
                                 "    {}\n    x[0] = 1\n}}\n",
                                 use)),
            (Founds{{.line = 8, .at = "w = y", .code = "NX0201"},
                    {.line = 10, .at = at, .code = code}}))
            << use;
    }
}

// More views, owners and accesses than one batch has room for.
TEST(OwnershipLoans, ManyViewsAreToldApart) {
    constexpr std::size_t kOwners = 150;
    std::string text = "fn f(flag: bool";
    for (std::size_t at = 0; at < kOwners; ++at) {
        std::format_to(std::back_inserter(text), ", edit b{}: Vec<u8>", at);
    }
    text += ") {\n";
    for (std::size_t at = 0; at < kOwners; ++at) {
        std::format_to(std::back_inserter(text), "    var v{0}: View<u8> = b{0}\n", at);
    }
    // One is dead, and one is bound again, before its owner is cleared.
    text += "    v75 = b0[..]\n    if flag {\n    }\n";
    for (std::size_t at = 0; at < kOwners; ++at) {
        std::format_to(std::back_inserter(text), "    b{}.clear()\n", at);
    }
    for (std::size_t at = 0; at < kOwners; ++at) {
        if (at != 100) {
            std::format_to(std::back_inserter(text), "    _ = v{}.len\n", at);
        }
    }
    text += "}\n";
    Founds expected;
    for (std::size_t at = 0; at < kOwners; ++at) {
        if (at != 75 && at != 100) {
            // The header, the views, and the three lines after them.
            expected.push_back({.line = static_cast<std::int64_t>(1 + kOwners + 3 + at + 1),
                                .at = std::format("b{}.clear", at),
                                .code = "NX0201"});
        }
    }
    EXPECT_EQ(found_in(text), expected);
}

// ----- Views through the result of a call -----

// The result holds what the argument at the origin lends or views, from the signature alone.
TEST(OwnershipLoans, AResultHoldsWhatItsOriginArgumentDoes) {
    constexpr std::string_view kProgram{
        "fn f(edit p: Vec<u8>, q: View<u8>, o: Option<u8>) -> usize {{\n    {}\n"
        "    p.clear()\n    return v.len\n}}\n"};
    // However the view gets from the call to the binding.
    for (const std::string_view view :
         {"let v = head(p)",
          "let v = head(p[1..])",
          "let v = head(p)[1..]",
          "let v = whole(p)",
          "let v = head(head(p))",
          "let v = head(whole(p)[..1])[..1]",
          "let u: View<u8> = p\n    let v = head(u)",
          "let u = head(p)\n    let v = u[1..]",
          "let v = payload(p) catch q",
          "let v = payload(p) catch |_e| {\n        return 0\n    }",
          "let v = payload(q) catch head(p)",
          "let r = payload(p)\n    let v = r catch q",
          "let v = match maybe(p) { .some(u) => u, .none => q }",
          "let v = match payload(p) { .ok(u) => u, .err(_) => q }",
          "let v = match maybe(p) { .some(u) => head(u), .none => q }",
          "let h = maybe(p)\n    let v = match h { .some(u) => u, .none => q }",
          R"(let h: Option<View<u8>> = .some(p[..])
    let v = match forward(h) { .some(u) => u, .none => q })",
          "let v = match forward(.some(p[..])) { .some(u) => u, .none => q }",
          "let v = head(match o { .some(_) => p[..], .none => q })",
          "let v = match o { .some(_) => head(p), .none => q }",
          "var v = q\n    v = head(p)",
          "let v = after_void(nothing(), p)"}) {
        const auto lines = std::ranges::count(view, '\n');
        EXPECT_EQ(found_in(std::format(kProgram, view)),
                  (Founds{{.line = 3 + lines, .at = "p.clear", .code = "NX0201"}}))
            << view;
    }
    // What is of another owner, of none, or not used again.
    for (const std::string_view view :
         {"let v = head(q)", "let v = head([])", "let v = head([1, 2])",
          "var v = head(p)\n    v = head(q)", "let n = head(p).len\n    let v = q[n..]",
          "let u = head(p)\n    let v = q[u.len..]", "let v = select(q, p)"}) {
        EXPECT_EQ(found_in(std::format(kProgram, view)), Founds{}) << view;
    }
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) -> usize throws(E) {\n    let v = payload(p)?\n"
                 "    p.clear()\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(take p: Vec<u8>) -> usize {\n    let v = head(p)\n    let q = p\n"
                 "    return v.len + q.len\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        // The origin that `from` names, and not the other parameter.
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>) -> usize {\n"
                 "    let v = select(p, q)\n    q.clear()\n    p.clear()\n    return v.len\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"}}},
        // A struct is lent as a whole.
        {.text = "fn first(pair: Pair) -> View<u8> from pair { return pair.first }\n"
                 R"(fn f(edit pair: Pair) -> usize {
    let v = first(pair)
    pair.second.clear()
    return v.len
}
)",
         .found = {{.line = 4, .at = "pair.second.clear", .code = "NX0201"}}},
        // An element of a view is what the view is of.
        {.text =
             R"(fn f(edit all: Vec<Vec<u8>>) -> usize {
    let vs: View<Vec<u8>> = all
    let v = whole(vs[0])
    all.clear()
    return v.len
}
)",
         .found = {{.line = 4, .at = "all.clear", .code = "NX0201"}}},
        {.text = "fn f(edit all: Vec<Vec<u8>>) -> usize {\n    let v = whole(all[0])\n"
                 "    all.clear()\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "all.clear", .code = "NX0201"}}},
    });
}

TEST(OwnershipLoans, AResultIsFollowedAroundALoop) {
    expect_clean({
        "fn f(edit p: Vec<u8>, q: View<u8>, n: usize) -> usize {\n    var v = q\n"
        "    for _ in 0..n {\n        v = head(p)\n        _ = v.len\n        p.clear()\n"
        "        v = q\n    }\n    return v.len\n}\n",
    });
    expect_rejected({
        // A pass clears what the one before it viewed, for the use after the loop.
        {.text = "fn f(edit p: Vec<u8>, q: View<u8>, n: usize) -> usize {\n    var v = q\n"
                 "    for _ in 0..n {\n        v = head(p)\n        p.clear()\n    }\n"
                 "    return v.len\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>, q: View<u8>, n: usize) {\n    var v = q\n"
                 "    for _ in 0..n {\n        _ = v.len\n        v = head(p)\n        p.clear()\n"
                 "    }\n}\n",
         .found = {{.line = 6, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>, n: usize) -> usize {\n    var v = head(p)\n"
                 "    for _ in 0..n {\n        v = head(v)[..1]\n    }\n    p.clear()\n"
                 "    return v.len\n}\n",
         .found = {{.line = 6, .at = "p.clear", .code = "NX0201"}}},
        // On one way out of the loop it is of a local.
        {.text =
             "fn f(q: View<u8>, n: usize) -> View<u8> {\n    let t: [u8; 1] = [1]\n"
             "    var v = q\n    for _ in 0..n {\n        v = head(t)\n    }\n    return v\n}\n",
         .found = {{.line = 7, .at = "return v", .code = "NX0202"}}},
    });
}

// A ViewMut that a call gives is exclusive, also inside an Option, and a View is not, also where
// it is borrowed from a ViewMut.
TEST(OwnershipLoans, AResultIsExclusiveWhereItsTypeIs) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    let w = whole_mut(p)\n    _ = p.len\n"
                 "    w[0] = 1\n}\n",
         .found = {{.line = 3, .at = "p.len", .code = "NX0209"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    let w = whole_mut(p)\n    p.clear()\n"
                 "    w[0] = 1\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    let o = maybe_mut(p)\n    _ = p.len\n"
                 "    _ = o\n}\n",
         .found = {{.line = 3, .at = "p.len", .code = "NX0209"}}},
        {.text = "fn f(edit p: Vec<u8>) throws(E) {\n    let w = try_mut(p)?\n    _ = p.len\n"
                 "    w[0] = 1\n}\n",
         .found = {{.line = 3, .at = "p.len", .code = "NX0209"}}},
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>) {\n    let x = whole_mut(q)\n"
                 "    let w = try_mut(p) catch x\n    _ = p.len\n    _ = q.len\n    w[0] = 1\n}\n",
         .found = {{.line = 4, .at = "p.len", .code = "NX0209"},
                   {.line = 5, .at = "q.len", .code = "NX0209"}}},
        // Through a chain of them.
        {.text = "fn f(edit p: Vec<Vec<u8>>) {\n    let w: ViewMut<Vec<u8>> = p\n"
                 "    let x = rows(w)\n    let y = rows(x)\n    _ = p.len\n    y[0].clear()\n}\n",
         .found = {{.line = 5, .at = "p.len", .code = "NX0209"}}},
        // What is only read may be read, and not edited.
        {.text = "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n    let o = peek(w)\n"
                 "    _ = w.len\n    w[0] = 1\n    _ = o\n}\n",
         .found = {{.line = 5, .at = "w[0] = 1", .code = "NX0201"}}},
    });
    expect_clean({
        R"(fn f(edit p: Vec<u8>) {
    let w = whole_mut(p)
    w[0] = 1
    _ = p.len
    let x = whole_mut(p)
    x[0] = 1
    p.clear()
}
)",
        R"(fn f(edit p: Vec<u8>) {
    let w: ViewMut<u8> = p
    let o = peek(w)
    _ = w.len
    _ = p.len
    _ = o
}
)",
        "fn f(edit p: Vec<u8>) {\n    let o = peek(p)\n    _ = p.len\n    _ = o\n}\n",
        "fn f(edit p: Vec<u8>) {\n    let v = viewed(p)\n    _ = p.len\n    _ = v.len\n}\n",
        R"(fn f(edit p: Vec<u8>, n: usize) {
    var w = whole_mut(p)
    for _ in 0..n {
        w[0] = 1
        w = whole_mut(p)
    }
}
)",
    });
}

// A result that nothing names is lent as any operand is.
TEST(OwnershipLoans, AResultThatNothingNamesIsLentToItsStatement) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) {\n    view_n(head(p), empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    append_view(p, head(p))\n}\n",
         .found = {{.line = 2, .at = "head(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    append_view(p, head(head(p)[1..]))\n}\n",
         .found = {{.line = 2, .at = "head(head(p)[1..])", .code = "NX0204"}}},
        {.text =
             "fn f(edit p: Vec<u8>) {\n    write_both(whole_mut(p)[..1], whole_mut(p)[1..])\n}\n",
         .found = {{.line = 2, .at = "whole_mut(p)[1..]", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) -> u8 {\n    return head(p)[empty_out(p)]\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    fill_n(whole_mut(p)[1..], empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "empty_out(p)", .code = "NX0204"}}},
        {.text = "fn f(take p: Vec<u8>) {\n    view_n(head(p), consume_len(take p))\n}\n",
         .found = {{.line = 2, .at = "consume_len(take p)", .code = "NX0203"}}},
        // A named view supplies it.
        {.text = "fn f(edit p: Vec<u8>) {\n    let v: View<u8> = p\n"
                 "    view_n(head(v), empty_out(p))\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
    });
    expect_clean({
        "fn f(edit p: Vec<u8>) {\n    view_n(head(p), p.len)\n    resize(p, head(p).len)\n"
        "    n_view(empty_out(p), head(p))\n    two_views(head(p), head(p))\n}\n",
        "fn f(edit p: Vec<u8>, edit q: Vec<u8>) {\n    append_view(p, head(q))\n"
        "    write_both(whole_mut(p)[..], whole_mut(q)[..])\n    view_n(head(p), empty_out(q))\n}\n",
    });
}

// The call edits what it is given to edit, and what is bound to its result does not edit it again.
TEST(OwnershipLoans, AnEditByTheCallThatGivesAViewMutHasOneReport) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    let a = whole(p)\n"
                 "    let w = cells(p[1..])\n    w[0] = 1\n    return a.len\n}\n",
         .found = {{.line = 3, .at = "p[1..]", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>) -> usize throws(E) {\n    let a = whole(p)\n"
                 "    let w = try_cells(p[1..])?\n    w[0] = 1\n    return a.len\n}\n",
         .found = {{.line = 3, .at = "p[1..]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) {\n    let a = rows(w)\n"
                 "    let b = rows(w[1..])\n    b[0].clear()\n    a[0].clear()\n}\n",
         .found = {{.line = 3, .at = "w[1..]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) -> usize {\n    let a = row(w)\n"
                 "    let b = whole_mut(w[1])\n    b[0] = 1\n    return a.len\n}\n",
         .found = {{.line = 3, .at = "w[1]", .code = "NX0201"}}},
        // The other arm forms its view itself.
        {.text = "fn f(edit p: Vec<u8>, edit q: Vec<u8>, o: Option<u8>) -> usize {\n"
                 "    let a = whole(q)\n"
                 "    let w: ViewMut<u8> = match o { .some(_) => cells(p[1..]), .none => q }\n"
                 "    w[0] = 1\n    return a.len\n}\n",
         .found = {{.line = 3, .at = "q", .code = "NX0201"}}},
    });
}

// The elements of a ViewMut may be owners, so what is borrowed from it keeps its binding too.
TEST(OwnershipLoans, AResultBorrowedFromAViewMutHoldsItsBinding) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) -> usize {\n    let r = row(w)\n"
                 "    w[0].clear()\n    return r.len\n}\n",
         .found = {{.line = 3, .at = "w[0]", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<Vec<u8>>) -> usize {\n    let w: ViewMut<Vec<u8>> = p\n"
                 "    let r = row(w)\n    p.clear()\n    return r.len\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) -> usize {\n    let r = row(w[1..])\n"
                 "    w[0].clear()\n    return r.len\n}\n",
         .found = {{.line = 3, .at = "w[0]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) -> usize {\n    let x = rows(w)\n"
                 "    let r = row(x)\n    w[0].clear()\n    return r.len\n}\n",
         .found = {{.line = 4, .at = "w[0]", .code = "NX0201"}}},
    });
    expect_clean({
        R"(fn f(edit w: ViewMut<Vec<u8>>) -> usize {
    let r = row(w)
    let n = r.len + w[0].len
    w[0].clear()
    return n
}
)",
        // The binding owns nothing, so what is borrowed through it outlives it.
        R"(fn f(edit p: Vec<Vec<u8>>) -> View<u8> {
    let w: ViewMut<Vec<u8>> = p
    return row(w)
}
)",
        R"(fn f(edit p: Vec<Vec<u8>>) -> View<u8> {
    let w: ViewMut<Vec<u8>> = p
    let x = rows(w)
    let y = rows(x)
    let r = row(y)
    return r
}
)",
        R"(fn f(edit p: Vec<Vec<u8>>) -> View<u8> {
    let w: ViewMut<Vec<u8>> = p
    return row(rows(rows(w)[..])[..])
}
)",
        R"(fn f(edit p: Vec<Vec<u8>>) -> usize {
    var v: View<u8> = []
    {
        let w: ViewMut<Vec<u8>> = p
        v = row(w)
    }
    return v.len
}
)",
        "fn f(edit w: ViewMut<Vec<u8>>) -> View<u8> => row(w)\n",
        "fn f(edit w: ViewMut<Vec<u8>>) -> ViewMut<Vec<u8>> => rows(w)\n",
    });
}

// The new value of a var replaces the old one, so no name reaches what it was borrowed through.
// Each program uses the var once more after the edit through it.
TEST(OwnershipLoans, AViewMutThatReplacesItselfDoesNotHoldItsBinding) {
    expect_clean({
        R"(fn f(edit w: ViewMut<Vec<u8>>) {
    var x = rows(w)
    x = rows(x)
    x[0].clear()
    x[0].clear()
}
)",
        R"(fn f(edit w: ViewMut<Vec<u8>>) -> usize {
    var x = rows(w)
    x = rows(x)
    let n = x.len
    x[0].clear()
    return n
}
)",
        R"(fn f(edit w: ViewMut<Vec<u8>>) {
    var x = rows(w)
    x = rows(x)
    x = rows(x)
    x[0].clear()
    x[0].clear()
}
)",
        R"(fn f(edit w: ViewMut<Vec<u8>>) {
    var x = rows(w)
    x = rows(rows(x)[..])
    x[0].clear()
    x[0].clear()
}
)",
        R"(fn f(edit w: ViewMut<Vec<u8>>, n: usize) {
    var x = rows(w)
    for _ in 0..n {
        x[0].clear()
        x = rows(x)
    }
    x[0].clear()
}
)",
        R"(fn f(edit w: ViewMut<Vec<u8>>, flag: bool) {
    var x = rows(w)
    if flag {
        x = rows(x)
    }
    x[0].clear()
    x[0].clear()
}
)",
        R"(fn f(edit w: ViewMut<Vec<u8>>) {
    var x = rows(w)
    x = rows(x[1..])
    x[0].clear()
    x[0].clear()
}
)",
        R"(fn f(edit w: ViewMut<Vec<u8>>) throws(E) {
    var x = rows(w)
    x = try_rows(x)?
    x[0].clear()
    x[0].clear()
}
)",
        R"(fn f(edit w: ViewMut<Vec<u8>>) {
    var x = rows(w)
    x = try_rows(x) catch |e| {
        return
    }
    x[0].clear()
    x[0].clear()
}
)",
        R"(fn f(edit w: ViewMut<Vec<u8>>) {
    var x = rows(w)
    x = rows(x)
    x[0].clear()
    w[0].clear()
}
)",
    });
}

TEST(OwnershipLoans, AViewMutThatReplacesItselfHoldsWhatTheOldOneViewed) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) {\n    var x = rows(w)\n    x = rows(x)\n"
                 "    w[0].clear()\n    x[0].clear()\n}\n",
         .found = {{.line = 4, .at = "w[0]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) {\n    var x = rows(w)\n    x = rows(x)\n"
                 "    x = rows(x)\n    w[0].clear()\n    x[0].clear()\n}\n",
         .found = {{.line = 5, .at = "w[0]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>, flag: bool) {\n    var x = rows(w)\n"
                 "    if flag {\n        x = rows(x)\n    }\n    w[0].clear()\n"
                 "    x[0].clear()\n}\n",
         .found = {{.line = 6, .at = "w[0]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>, n: usize) {\n    var x = rows(w)\n"
                 "    for _ in 0..n {\n        x[0].clear()\n        x = rows(x)\n"
                 "        w[0].clear()\n    }\n}\n",
         .found = {{.line = 6, .at = "w[0]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) throws(E) {\n    var x = rows(w)\n"
                 "    x = try_rows(x)?\n    w[0].clear()\n    x[0].clear()\n}\n",
         .found = {{.line = 4, .at = "w[0]", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<Vec<u8>>) {\n    let v: ViewMut<Vec<u8>> = p\n"
                 "    var x = rows(v)\n    x = rows(x)\n    p.clear()\n    x[0].clear()\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<Vec<u8>>) {\n    let v: ViewMut<Vec<u8>> = p\n"
                 "    var x = rows(v)\n    x = rows(x)\n    _ = p.len\n    x[0].clear()\n}\n",
         .found = {{.line = 5, .at = "p.len", .code = "NX0209"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>, take p: Vec<Vec<u8>>)"
                 " -> ViewMut<Vec<u8>> from w {\n    var x: ViewMut<Vec<u8>> = p\n"
                 "    x = rows(x)\n    return x\n}\n",
         .found = {{.line = 4, .at = "return x", .code = "NX0202"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>, edit p: Vec<Vec<u8>>)"
                 " -> ViewMut<Vec<u8>> from w {\n    var x: ViewMut<Vec<u8>> = p\n"
                 "    x = rows(x)\n    return x\n}\n",
         .found = {{.line = 4, .at = "return x", .code = "NX0205"}}},
    });
}

// What the call may have stored in the old value is behind the new one too, which is a copy of the
// result. The binding itself has it, and not only the caller.
TEST(OwnershipLoans, AViewMutThatReplacesItselfHoldsWhatTheCallMayStore) {
    EXPECT_EQ(
        said_of("fn keep(edit v: ViewMut<View<u8>>, s: View<u8>) -> ViewMut<View<u8>> from v {\n"
                "    return keep(v, s)\n}\n"
                "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    var x = again(w)\n"
                "    x = keep(x, p[..])\n    p.clear()\n    _ = x[0].len\n}\n"),
        (Saids{{.at = "p.clear", .message = "`p` is edited while `x` holds a view of it"},
               {.at = "p[..]", .message = "the view starts here"},
               {.at = "x", .message = "`x` is last used here"}}));
}

// A call that stores what the new value leads to, a store made on each pass of a loop, and a value
// that is reached only through what was stored.
TEST(OwnershipLoans, AViewMutThatReplacesItselfKeepsWhatIsStoredAroundIt) {
    EXPECT_EQ(
        found_in(
            "fn f(edit w: ViewMut<Vec<u8>>, edit out: ViewMut<View<u8>>) {\n"
            "    var x = rows(w)\n    x = rows(x)\n    store_first(out, x)\n    x[0].clear()\n}\n"),
        (Founds{{.line = 5, .at = "x[0]", .code = "NX0201"}}));
    EXPECT_EQ(
        found_in("fn keep(edit v: ViewMut<View<u8>>, s: View<u8>) -> ViewMut<View<u8>> from v {\n"
                 "    return keep(v, s)\n}\n"
                 "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, n: usize) {\n"
                 "    var x = again(w)\n    for _ in 0..n {\n        p.clear()\n"
                 "        x = keep(x, p[..])\n    }\n}\n"),
        (Founds{{.line = 7, .at = "p.clear", .code = "NX0201"}}));
    EXPECT_EQ(
        found_in(
            "fn pick(edit a: ViewMut<ViewMut<u8>>, edit b: ViewMut<u8>) -> ViewMut<u8> from a {\n"
            "    return pick(a, b)\n}\n"
            "fn under(edit w: ViewMut<u8>) -> ViewMut<u8> from w { return under(w) }\n"
            "fn f(edit ws: ViewMut<ViewMut<u8>>, edit w: ViewMut<u8>) {\n"
            "    var x = under(w)\n    x = pick(ws, x)\n    x[0] = 1\n}\n"),
        (Founds{{.line = 7, .at = "x = pick(ws, x)", .code = "NX0201"},
                {.line = 8, .at = "x[0] = 1", .code = "NX0201"}}));
}

// Every other view through the old value or the new one still holds the binding.
TEST(OwnershipLoans, AViewMutThatReplacesItselfFreesNoOtherView) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) {\n    var x = rows(w)\n    x = rows(x)\n"
                 "    let y = rows(x)\n    x[0].clear()\n    y[0].clear()\n}\n",
         .found = {{.line = 5, .at = "x[0]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) -> usize {\n    var x = rows(w)\n"
                 "    x = rows(x)\n    let r = row(x)\n    x[0].clear()\n    return r.len\n}\n",
         .found = {{.line = 5, .at = "x[0]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) -> usize {\n    var x = rows(w)\n"
                 "    let r = row(x)\n    x = rows(x)\n    return r.len\n}\n",
         .found = {{.line = 4, .at = "x = rows(x)", .code = "NX0201"},
                   {.line = 4, .at = "x", .code = "NX0201"}}},
        // On the next pass, of the value before.
        {.text = "fn f(edit w: ViewMut<Vec<u8>>, n: usize) {\n    var x = rows(w)\n"
                 "    var r: View<u8> = []\n    for _ in 0..n {\n        _ = r.len\n"
                 "        x = rows(x)\n        r = row(x)\n        x[0].clear()\n    }\n}\n",
         .found = {{.line = 8, .at = "x[0]", .code = "NX0201"}}},
        // A binding between them has a name for the old value.
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) {\n    var x = rows(w)\n    let y = rows(x)\n"
                 "    x = y\n    x[0].clear()\n    x[0].clear()\n}\n",
         .found = {{.line = 4, .at = "x = y", .code = "NX0201"},
                   {.line = 5, .at = "x[0]", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<Vec<u8>>) {\n    var x = rows(w)\n    var y = rows(x)\n"
                 "    y = rows(y)\n    x[0].clear()\n    y[0].clear()\n}\n",
         .found = {{.line = 5, .at = "x[0]", .code = "NX0201"}}},
        // What another binding lends to the new value stays lent.
        {.text = "fn f(edit w: ViewMut<Vec<u8>>, edit z: ViewMut<Vec<u8>>, o: Option<u8>) {\n"
                 "    var x = rows(w)\n    let y = rows(z)\n"
                 "    x = match o { .some(_) => rows(x), .none => rows(y) }\n"
                 "    x[0].clear()\n    y[0].clear()\n    x[0].clear()\n}\n",
         .found = {{.line = 6, .at = "y[0]", .code = "NX0201"}}},
        // So does what is given by a name in a pattern.
        {.text = "fn maybe_rows(edit w: ViewMut<Vec<u8>>) -> Option<ViewMut<Vec<u8>>> {\n"
                 "    return maybe_rows(w)\n}\n"
                 "fn f(edit w: ViewMut<Vec<u8>>) {\n    var x = rows(w)\n"
                 "    match maybe_rows(x) {\n        .some(m) => {\n            x = rows(m)\n"
                 "            x[0].clear()\n            x[0].clear()\n        }\n"
                 "        .none => {}\n    }\n}\n",
         .found = {{.line = 8, .at = "x = rows(m)", .code = "NX0201"},
                   {.line = 9, .at = "x[0]", .code = "NX0201"}}},
        // The caller has what the call may have stored in out.
        {.text = "fn f(edit w: ViewMut<Vec<u8>>, edit out: ViewMut<View<u8>>) {\n"
                 "    var x = rows(w)\n    x = keep_rows(x, out)\n}\n",
         .found = {{.line = 3, .at = "x = keep_rows(x, out)", .code = "NX0201"}}},
    });
}

// An argument that is an owner is lent where it stands, and only a real temporary ends with the
// statement.
TEST(OwnershipLoans, AResultOutlivesWhatItsArgumentOwns) {
    expect_clean({
        "fn f(p: Vec<u8>) -> View<u8> {\n    let v = whole(p)\n    return v\n}\n",
        "fn f(s: String) -> str {\n    let v = text(s)\n    return v\n}\n",
        "fn f(a: [u8; 2]) -> View<u8> {\n    let v = pair_of(a)\n    return v\n}\n",
        Text{"fn f(take p: Vec<u8>, take s: String) -> usize {\n    let a: [u8; 2] = [1, 2]\n"
             "    let u = whole(p)\n    let v = pair_of(a)\n    let w = text(s)\n"
             "    return u.len + v.len + w.len\n}\n"},
        // A temporary lasts as long as its statement.
        "fn f(take p: Vec<u8>) -> usize {\n    return whole(pass(take p)).len\n}\n",
        "fn f(n: u8) {\n    view_n(pair_of([n, n]), 1)\n}\n",
        // The storage of a constant and static data end with nothing.
        R"(const k: [u8; 2] = [1, 2]
fn f() -> View<u8> {
    let v = pair_of(k)
    return head(v)
}
)",
        "const k: [u8; 2] = [1, 2]\nfn f() -> View<u8> {\n    return head(k[1..])\n}\n",
        "fn f() -> View<u8> {\n    return head([1, 2])\n}\n",
        // Nothing is borrowed where the signature has no origin.
        "fn f(take x: Pair) -> View<u8> {\n    return fixed(x)\n}\n",
        Text{"fn f(edit x: Pair) -> usize {\n    let v = fixed(x)\n    x.first.clear()\n"
             "    return v.len\n}\n"},
    });
    expect_rejected({
        {.text = "fn f(take p: Vec<u8>) {\n    let v = whole(pass(take p))\n}\n",
         .found = {{.line = 2, .at = "let v = whole(pass(take p))", .code = "NX0202"}}},
        {.text = "fn f(take p: Vec<u8>, q: View<u8>) {\n    var v = q\n"
                 "    v = head(whole(pass(take p))[1..])\n    _ = v.len\n}\n",
         .found = {{.line = 3, .at = "v = head(whole(pass(take p))[1..])", .code = "NX0202"}}},
        {.text = "fn f(n: u8) {\n    let v = pair_of([n, n])\n}\n",
         .found = {{.line = 2, .at = "let v = pair_of([n, n])", .code = "NX0202"}}},
        {.text = "fn f(n: u8) {\n    let v = head([n])\n}\n",
         .found = {{.line = 2, .at = "let v = head([n])", .code = "NX0202"}}},
        {.text = "fn made() -> String { return made() }\nfn f() {\n    let v = text(made())\n}\n",
         .found = {{.line = 3, .at = "let v = text(made())", .code = "NX0202"}}},
        {.text = "fn f(take p: Vec<u8>) {\n    let o = maybe(pass(take p))\n}\n",
         .found = {{.line = 2, .at = "let o = maybe(pass(take p))", .code = "NX0202"}}},
        {.text = "fn f(take p: Vec<u8>, q: View<u8>) {\n"
                 "    let v = payload(pass(take p)) catch q\n}\n",
         .found = {{.line = 2, .at = "let v = payload(pass(take p)) catch q", .code = "NX0202"}}},
        {.text = "fn f(take p: Vec<u8>) -> View<u8> {\n    return whole(p)\n}\n",
         .found = {{.line = 2, .at = "return whole(p)", .code = "NX0202"}}},
        {.text = "fn f(q: View<u8>) -> View<u8> throws(E) {\n    let a: [u8; 1] = [1]\n"
                 "    return payload(a)?\n}\n",
         .found = {{.line = 3, .at = "return payload(a)?", .code = "NX0202"}}},
        {.text = "fn f(q: View<u8>) -> usize {\n    var v = q\n    {\n"
                 "        let a: [u8; 1] = [1]\n        v = head(a)\n    }\n    return v.len\n}\n",
         .found = {{.line = 7, .at = "v.len", .code = "NX0202"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, take p: Vec<u8>) {\n    w[0] = whole(p)\n}\n",
         .found = {{.line = 2, .at = "w[0] = whole(p)", .code = "NX0202"}}},
    });
}

// An Option of a view passes on what that views, and is no owner itself.
TEST(OwnershipLoans, AResultBorrowedFromAnOptionOfAViewDoesNotHoldTheOption) {
    expect_clean({
        "fn f(p: Vec<u8>) -> Option<View<u8>> {\n    let h: Option<View<u8>> = .some(p[..])\n"
        "    return forward(h)\n}\n",
        "fn f(p: Vec<u8>) {\n    var h: Option<View<u8>> = .some(p[..])\n"
        "    let o = forward(h)\n    h = .none\n    _ = o\n}\n",
    });
    expect_rejected({
        {.text = "fn f(take p: Vec<u8>) -> Option<View<u8>> {\n"
                 "    let h: Option<View<u8>> = .some(p[..])\n    return forward(h)\n}\n",
         .found = {{.line = 3, .at = "return forward(h)", .code = "NX0202"}}},
    });
}

// NX0205 sees through a call as NX0201 does.
TEST(OwnershipLoans, AResultReturnedFromAnotherOriginIsRefused) {
    expect_rejected({
        {.text = "fn f(input: View<u8>, scratch: Vec<u8>) -> View<u8> from input {\n"
                 "    return whole(scratch)\n}\n",
         .found = {{.line = 2, .at = "return whole(scratch)", .code = "NX0205"}}},
        {.text = "fn f(input: View<u8>, other: View<u8>) -> View<u8> from input throws(E) {\n"
                 "    let v = payload(other)?\n    return v\n}\n",
         .found = {{.line = 3, .at = "return v", .code = "NX0205"}}},
        {.text = "fn f(pair: Pair) -> View<u8> {\n    return whole(pair.first)\n}\n",
         .found = {{.line = 2, .at = "return whole(pair.first)", .code = "NX0205"}}},
        // What ends with the function comes first.
        {.text = "fn f(a: View<u8>, b: View<u8>, o: Option<u8>) -> View<u8> from a {\n"
                 "    let t: [u8; 1] = [1]\n"
                 "    return match o { .some(_) => head(b), .none => head(t) }\n}\n",
         .found = {{.line = 3,
                    .at = "return match o { .some(_) => head(b), .none => head(t) }",
                    .code = "NX0202"}}},
    });
    expect_clean({
        "fn f(input: View<u8>, scratch: Vec<u8>) -> View<u8> from scratch {\n"
        "    return whole(scratch)\n}\n",
        "fn f(input: View<u8>, scratch: Vec<u8>) -> View<u8> from input {\n"
        "    return select(input, scratch)\n}\n",
        "fn f(pair: Pair) -> View<u8> from pair {\n    return whole(pair.first)\n}\n",
    });
}

TEST(OwnershipLoans, AMethodBorrowsFromItsReceiverOrAParameter) {
    constexpr std::string_view kFrame{
        "struct Frame {\n    b: Vec<u8>\n    fn all() -> View<u8> { return b }\n"
        "    edit fn cells() -> ViewMut<u8> { return b }\n"
        "    fn pick(v: View<u8>) -> View<u8> from v { return v }\n"
        "    static fn of(n: u8, v: View<u8>) -> View<u8> { return v }\n}\n"};

    struct Use {
        std::string_view text;
        Founds found;
    };

    for (const auto& [text, found] : {
             Use{.text = "let v = x.all()\n    x.b.clear()\n    _ = v.len",
                 .found = {{.line = 10, .at = "x.b.clear", .code = "NX0201"}}},
             Use{.text = "let v = x.pick(p)\n    x.b.clear()\n    _ = v.len", .found = {}},
             Use{.text = "let v = x.pick(p)\n    p.clear()\n    _ = v.len",
                 .found = {{.line = 10, .at = "p.clear", .code = "NX0201"}}},
             Use{.text = "let v = Frame.of(1, p)\n    p.clear()\n    _ = v.len",
                 .found = {{.line = 10, .at = "p.clear", .code = "NX0201"}}},
             Use{.text = "let w = x.cells()\n    _ = x.b.len\n    w[0] = 1",
                 .found = {{.line = 10, .at = "x.b.len", .code = "NX0209"}}},
             Use{.text = "view_n(x.all(), empty_out(x.b))",
                 .found = {{.line = 9, .at = "empty_out(x.b)", .code = "NX0204"}}},
             Use{.text = "append_view(x.b, x.all())",
                 .found = {{.line = 9, .at = "x.all()", .code = "NX0204"}}},
             Use{.text = "let v = Frame { b: pass(take q) }.all()",
                 .found = {{.line = 9,
                            .at = "let v = Frame { b: pass(take q) }.all()",
                            .code = "NX0202"}}},
         }) {
        EXPECT_EQ(found_in(std::format("{}fn f(edit x: Frame, edit p: Vec<u8>,"
                                       " take q: Vec<u8>) {{\n    {}\n}}\n",
                                       kFrame, text)),
                  found)
            << text;
    }
}

TEST(OwnershipLoans, ABuiltInMethodBorrowsFromItsReceiver) {
    expect_rejected({
        {.text =
             "fn f(take s: String) -> View<u8> {\n    let t = text(s)\n    return t.bytes()\n}\n",
         .found = {{.line = 3, .at = "return t.bytes()", .code = "NX0202"}}},
        {.text = "fn eat(take s: String) { }\nfn f(take s: String) -> usize {\n"
                 "    let v = text(s).bytes()\n    eat(take s)\n    return v.len\n}\n",
         .found = {{.line = 4, .at = "s", .code = "NX0201"}}},
        {.text = "fn f(vs: View<View<u8>>, a: View<u8>) -> Option<View<u8>> from a {\n"
                 "    return vs.get(0)\n}\n",
         .found = {{.line = 2, .at = "return vs.get(0)", .code = "NX0205"}}},
        {.text = "fn f(vs: View<str>, a: str) -> str from a {\n"
                 "    return match vs.get(0) { .some(s) => s, .none => a }\n}\n",
         .found = {{.line = 2,
                    .at = "return match vs.get(0) { .some(s) => s, .none => a }",
                    .code = "NX0205"}}},
    });
    expect_clean({
        "fn f() -> View<u8> {\n    return \"abc\".bytes()\n}\n",
        "fn f(s: str) -> View<u8> {\n    return s.bytes()\n}\n",
        "fn f(vs: View<View<u8>>) -> Option<View<u8>> {\n    return vs.get(0)\n}\n",
        // What is copied out holds nothing.
        "fn f(edit p: Vec<u8>) {\n    let n = p.get(0)\n    p.clear()\n    _ = n\n}\n",
    });
}

// What a use gives for T says whether the result may be of the argument.
TEST(OwnershipLoans, AResultIsBorrowedFromATypeParameterWhereItMayHoldStorage) {
    expect_clean({
        "fn outer<T: Bytes>(t: T) -> View<u8> from t { return of(t) }\n",
        "fn boxed<T: Bytes>(b: Box<T>) -> View<u8> from b { return b.all() }\n",
        "fn direct<T: Bytes>(b: Box<T>) -> View<u8> from b { return b.value.all() }\n",
        // A T that is Copy owns nothing, so what a method of it gives is static data.
        "fn copied<T: Bytes + Copy>(t: T) -> View<u8> { return t.all() }\n",
        "fn copied<T: Bytes + Copy>(t: T) -> View<u8> {\n    let v = of(t)\n    return v\n}\n",
        "fn copied<T: Bytes + Copy>(take t: T) -> View<u8> { return t.all() }\n",
        // Nor does a struct with no storage lend any.
        "fn f(edit x: Num) -> usize {\n    let v = of(x)\n    x.n = 2\n    return v.len\n}\n",
        "fn f(edit x: Num) -> usize {\n    let v = x.all()\n    x.n = 2\n    return v.len\n}\n",
        R"(fn f(edit b: Box<Num>) -> usize {
    let v = b.all()
    b.value.n = 2
    return v.len
}
)",
        "fn f(take x: Num) -> View<u8> {\n    return of(x)\n}\n",
        "fn f() -> View<u8> {\n    let v = of(Num { n: 1 })\n    return v\n}\n",
    });
    expect_rejected({
        {.text = "fn a<T: Bytes>(t: T) -> View<u8> {\n    return t.all()\n}\n",
         .found = {{.line = 2, .at = "return t.all()", .code = "NX0205"}}},
        {.text = "fn a<T: Bytes>(t: T) -> View<u8> {\n    return of(t)\n}\n",
         .found = {{.line = 2, .at = "return of(t)", .code = "NX0205"}}},
        {.text = "fn a<T: Bytes, U: Bytes>(t: T, u: U) -> View<u8> from t {\n"
                 "    return u.all()\n}\n",
         .found = {{.line = 2, .at = "return u.all()", .code = "NX0205"}}},
        {.text = "fn a<T: Bytes>(b: Box<T>) -> View<u8> {\n    return b.all()\n}\n",
         .found = {{.line = 2, .at = "return b.all()", .code = "NX0205"}}},
        {.text = "fn a<T: Bytes>(take t: T) -> View<u8> {\n    return t.all()\n}\n",
         .found = {{.line = 2, .at = "return t.all()", .code = "NX0202"}}},
        {.text = "struct Crate<T: Bytes> {\n    value: T\n    fn all() -> View<u8> {\n"
                 "        return value.all()\n    }\n}\n",
         .found = {{.line = 4, .at = "return value.all()", .code = "NX0205"}}},
        {.text = "fn same(take s: Held) -> Held { return s }\nfn f(take s: Held) {\n"
                 "    let v = of(same(take s))\n}\n",
         .found = {{.line = 3, .at = "let v = of(same(take s))", .code = "NX0202"}}},
        {.text = "fn f(edit s: Held) -> usize {\n    let v = of(s)\n    s.b.clear()\n"
                 "    return v.len\n}\n",
         .found = {{.line = 3, .at = "s.b.clear", .code = "NX0201"}}},
        {.text = "fn f(edit b: Box<Held>) -> usize {\n    let v = b.all()\n    b.value.b.clear()\n"
                 "    return v.len\n}\n",
         .found = {{.line = 3, .at = "b.value.b.clear", .code = "NX0201"}}},
        // A static call through a constraint, whose origin is a parameter.
        {.text = "interface Made { static fn made(n: u8, v: View<u8>) -> View<u8> }\n"
                 "fn f<T: Made>(edit p: Vec<u8>) -> usize {\n    let v = T.made(1, p)\n"
                 "    p.clear()\n    return v.len\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn eat<T>(take t: T) { eat(take t) }\nfn f<T: Bytes>(take t: T) -> usize {\n"
                 "    let v = t.all()\n    eat(take t)\n    return v.len\n}\n",
         .found = {{.line = 4, .at = "t", .code = "NX0201"}}},
    });
}

// ----- Calls that can store a view -----

// A target of each kind and what may be stored there, for the statements that follow.
constexpr std::string_view kStoring{
    "fn f<T: Bytes + Gives>(edit w: ViewMut<View<u8>>, edit ws: ViewMut<ViewMut<View<u8>>>,"
    " edit os: ViewMut<Option<View<u8>>>, edit b: ViewMut<u8>, edit x: ViewMut<Vec<u8>>,"
    " vs: View<View<u8>>, edit p: Vec<u8>, edit q: Vec<u8>, edit pair: Pair,"
    " edit held: Held, edit num: Num, edit t: T, edit box: Box<T>) {\n"};

// Each edit argument that is a ViewMut of views may hold, after the call, what every other read or
// edit argument holds or lends. The caller of the function has it too, up to the exit.
TEST(OwnershipLoans, ACallMayStoreAViewInAViewMutOfViews) {
    struct Storing {
        std::string_view call;
        std::string_view edit;
        std::string_view at;
        std::string_view target{"w"};
    };

    for (const auto& [call, edit, at, target] : {
             Storing{.call = "store(w, p[..])", .edit = "p.clear()", .at = "p.clear"},
             Storing{.call = "store(w, p)", .edit = "p.clear()", .at = "p.clear"},
             Storing{.call = "store_all(w, p)", .edit = "p.clear()", .at = "p.clear"},
             Storing{.call = "store(w, head(p))", .edit = "p.clear()", .at = "p.clear"},
             Storing{
                 .call = "let v = p[1..]\n    store(w, v)", .edit = "p.clear()", .at = "p.clear"},
             Storing{.call = "store(w[1..], p[..])", .edit = "p.clear()", .at = "p.clear"},
             Storing{.call = "store(again(w)[..], p[..])", .edit = "p.clear()", .at = "p.clear"},
             Storing{.call = "store(ws[0], p[..])",
                     .edit = "p.clear()",
                     .at = "p.clear",
                     .target = "ws"},
             Storing{.call = "store_deep(ws, p[..])",
                     .edit = "p.clear()",
                     .at = "p.clear",
                     .target = "ws"},
             Storing{.call = "store_some(os, maybe(p))",
                     .edit = "p.clear()",
                     .at = "p.clear",
                     .target = "os"},
             Storing{.call = "_ = stored(w, p[..])", .edit = "p.clear()", .at = "p.clear"},
             // What holds storage in it, and what may.
             Storing{.call = "store_pair(w, pair)",
                     .edit = "pair.first.clear()",
                     .at = "pair.first.clear"},
             Storing{.call = "store_of(w, held)", .edit = "held.b.clear()", .at = "held.b.clear"},
             Storing{.call = "store_of(w, t)", .edit = "touch(t)", .at = "t"},
             Storing{.call = "store_box(w, box)", .edit = "touch(box)", .at = "box"},
             // The receiver is an argument as any other is, by the signature of an interface too.
             Storing{.call = "held.give(w)", .edit = "held.b.clear()", .at = "held.b.clear"},
             Storing{.call = "t.give(w)", .edit = "touch(t)", .at = "t"},
             Storing{.call = "num.keep(w, p[..])", .edit = "p.clear()", .at = "p.clear"},
             // The elements of a ViewMut can be owners, so its binding is held.
             Storing{.call = "store_first(w, x)", .edit = "x[0].clear()", .at = "x[0]"},
         }) {
        const std::string text = std::format("{}    {}\n    {}\n", kStoring, call, edit);
        const std::int64_t line = 3 + std::ranges::count(call, '\n');
        EXPECT_EQ(found_in(text + "}\n"),
                  (Founds{{.line = line, .at = std::string{at}, .code = "NX0201"}}))
            << text;
        // The binding itself has it, and not only the caller.
        const Saids said = said_of(std::format("{}    _ = {}.len\n}}\n", text, target));
        EXPECT_TRUE(!said.empty() &&
                    said.front().message.contains(std::format("while `{}` holds", target)))
            << text;
        EXPECT_TRUE(!said.empty() &&
                    said.back() == (Said{.at = std::format("{}.len", target),
                                         .message = std::format("`{}` is last used here", target)}))
            << text;
        // What is done before the call is over.
        EXPECT_EQ(found_in(std::format("{}    {}\n    {}\n    _ = {}.len\n}}\n", kStoring, edit,
                                       call, target)),
                  Founds{})
            << edit << call;
    }
}

TEST(OwnershipLoans, ACallStoresNothingThatItsSignatureRulesOut) {
    for (const std::string_view statements : {
             // Reads, and an edit of another owner.
             "store(w, p[..])\n    _ = p.len\n    q.clear()",
             "store_all(w, p)\n    store(w, p[..])\n    view_n(p, p.len)",
             // The elements are no views, or there is nothing to store.
             "store_byte(b, p[..])\n    p.clear()",
             "store_n(w, p.len)\n    p.clear()",
             "store_of(w, num)\n    num.n = 2",
             // A shared view of views is not written through.
             "look(vs, p[..])\n    p.clear()",
             // Static data.
             R"(store(w, [1, 2])
    store(w, "ab".bytes())
    store(w, fixed(pair))
    pair.first.clear())",
         }) {
        const std::string text = std::format("{}    {}\n}}\n", kStoring, statements);
        EXPECT_EQ(found_in(text), Founds{}) << text;
    }
}

TEST(OwnershipLoans, WhatACallMayStoreIsFollowedOnEveryWay) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, flag: bool) {\n"
                 "    if flag {\n        store(w, p[..])\n    }\n    p.clear()\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, n: usize) {\n"
                 "    for _ in 0..n {\n        p.clear()\n        store(w, p[..])\n    }\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        // What the target is given to has the view too, and so has the one that it came from.
        {.text = "fn f(edit o: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    let w = again(o)\n"
                 "    store(w, p[..])\n    let x = w\n    p.clear()\n    _ = x[0].len\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit o: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    {\n"
                 "        let w = again(o)\n        store(w, p[..])\n    }\n    p.clear()\n}\n",
         .found = {{.line = 6, .at = "p.clear", .code = "NX0201"}}},
        // A match chooses the source.
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, edit q: Vec<u8>,"
                 " o: Option<u8>) {\n"
                 "    store(w, match o { .some(_) => p[..], .none => q[..] })\n    p.clear()\n"
                 "    q.clear()\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"},
                   {.line = 4, .at = "q.clear", .code = "NX0201"}}},
        // On the way to a failure.
        {.text = "fn try_store(edit w: ViewMut<View<u8>>, v: View<u8>) throws(E) { }\n"
                 "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) throws(E) {\n"
                 "    try_store(w, p[..])?\n    p.clear()\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"}}},
        // What was stored before stays there.
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, edit q: Vec<u8>) {\n"
                 "    store(w, p[..])\n    store(w, q[..])\n    p.clear()\n    q.clear()\n}\n",
         .found = {{.line = 4, .at = "p.clear", .code = "NX0201"},
                   {.line = 5, .at = "q.clear", .code = "NX0201"}}},
    });
    expect_clean({
        // The view that was stored, and not what the binding is given after.
        "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, q: Vec<u8>) {\n    var v = p[..]\n"
        "    v = q[..v.len]\n    store(w, v)\n    p.clear()\n}\n",
        "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, flag: bool) {\n    if flag {\n"
        "        store(w, p[..])\n    } else {\n        p.clear()\n    }\n}\n",
        // No edit of what a call may have stored a pass before.
        "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, n: usize) {\n    for i in 0..n {\n"
        "        store(w, p[i..])\n        store_all(w, p)\n    }\n}\n",
    });
}

// A match chooses the target, and each that it can give has the view after. It moves the ViewMut,
// so a later use, which is what shows that this one has the view, is refused for itself.
TEST(OwnershipLoans, EveryTargetThatAMatchCanGiveIsStoredIn) {
    for (const std::string_view target : {"c", "d"}) {
        const std::string text = std::format(
            "fn f(edit a: ViewMut<View<u8>>, edit b: ViewMut<View<u8>>, edit p: Vec<u8>,"
            " o: Option<u8>) {{\n    let c = again(a)\n    let d = again(b)\n"
            "    store((match o {{ .some(_) => c, .none => d }})[..], p[..])\n    p.clear()\n"
            "    _ = {}.len\n}}\n",
            target);
        EXPECT_EQ(
            all_said(check(text)),
            (Saids{
                {.at = "p.clear",
                 .message = std::format("`p` is edited while `{}` holds a view of it", target)},
                {.at = "p[..]", .message = "the view starts here"},
                {.at = std::format("{}.len", target),
                 .message = std::format("`{}` is last used here", target)},
                {.at = std::format("{}.len", target),
                 .message = std::format("`{}` is used after it was moved", target)},
                {.at = std::string{target}, .message = "moved here, as the value of this branch"}}))
            << text;
    }
}

// Each target may have all but itself.
TEST(OwnershipLoans, ACallMayStoreInSeveralTargets) {
    constexpr std::string_view kBoth{
        "fn both(edit a: ViewMut<View<u8>>, v: View<u8>, edit b: ViewMut<View<u8>>, u: View<u8>)"
        " { }\n"
        "fn f(edit a: ViewMut<View<u8>>, edit b: ViewMut<View<u8>>, edit p: Vec<u8>,"
        " edit q: Vec<u8>, s: View<u8>) -> usize {\n    both(a, p[..], b, q[..])\n"};
    EXPECT_EQ(found_in(std::format("{}    p.clear()\n    q.clear()\n    return 0\n}}\n", kBoth)),
              (Founds{{.line = 4, .at = "p.clear", .code = "NX0201"},
                      {.line = 5, .at = "q.clear", .code = "NX0201"}}));
    // One of the targets may be stored in the other, so neither is edited while that lasts.
    EXPECT_EQ(found_in(std::format("{}    a[0] = s\n    b[0] = s\n    return 0\n}}\n", kBoth)),
              (Founds{{.line = 4, .at = "a[0] = s", .code = "NX0201"},
                      {.line = 5, .at = "b[0] = s", .code = "NX0201"}}));
    EXPECT_EQ(found_in(std::format("{}    return a[0].len + b[0].len\n}}\n", kBoth)), Founds{});
    // The only target is not stored in itself.
    expect_clean({"fn f(edit w: ViewMut<View<u8>>, p: Vec<u8>) {\n    store(w, p[..])\n"
                  "    w[0] = p[..1]\n    store(w, p[1..])\n}\n"});
}

// What is stored for a ViewMut is held exclusively, if the call was given it to edit.
TEST(OwnershipLoans, ACallMayStoreAnExclusiveView) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<ViewMut<u8>>, edit p: Vec<u8>) {\n    store_mut(w, p)\n"
                 "    _ = p.len\n}\n",
         .found = {{.line = 3, .at = "p.len", .code = "NX0209"}}},
        {.text = "fn f(edit w: ViewMut<ViewMut<u8>>, edit p: Vec<u8>) {\n    store_mut(w, p)\n"
                 "    p.clear()\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn put_mut(edit w: ViewMut<ViewMut<u8>>, edit x: ViewMut<u8>) { }\n"
                 "fn f(edit w: ViewMut<ViewMut<u8>>, edit p: Vec<u8>) {\n"
                 "    let x: ViewMut<u8> = p\n    put_mut(w, x)\n    _ = p.len\n}\n",
         .found = {{.line = 5, .at = "p.len", .code = "NX0209"}}},
        // Held, and not exclusively: only a View of it can be stored.
        {.text = "fn put_edit(edit w: ViewMut<View<u8>>, edit b: Vec<u8>) { w[0] = b[..] }\n"
                 "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    put_edit(w, p)\n"
                 "    _ = p.len\n    p.clear()\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn put_read(edit w: ViewMut<ViewMut<u8>>, b: Vec<u8>) { }\n"
                 "fn f(edit w: ViewMut<ViewMut<u8>>, edit p: Vec<u8>) {\n    put_read(w, p)\n"
                 "    _ = p.len\n    p.clear()\n}\n",
         .found = {{.line = 5, .at = "p.clear", .code = "NX0201"}}},
        // Of two targets, one can hold it so.
        {.text = "fn two(edit w: ViewMut<View<u8>>, edit m: ViewMut<ViewMut<u8>>,"
                 " edit b: Vec<u8>) { }\n"
                 "fn f(edit w: ViewMut<View<u8>>, edit m: ViewMut<ViewMut<u8>>,"
                 " edit p: Vec<u8>) {\n    two(w, m, p)\n    _ = p.len\n}\n",
         .found = {{.line = 4, .at = "p.len", .code = "NX0209"}}},
    });
}

// It is a store, so what does not outlast the target is refused at the call (ADR 0019).
TEST(OwnershipLoans, ACallThatMayStoreAViewOfWhatEndsHasOneReport) {
    for (const std::string_view call : {
             "store(w, local[..])",
             "store(w, local)",
             "store(w, taken[..])",
             "store_all(w, taken)",
             "store_all(w, pass(take taken))",
             "store(w, head(whole(pass(take taken))))",
             "store(w, [n])",
             "store_pair(w, pair)",
             "store_of(w, held)",
             "held.give(w)",
             "stored(w, local)",
         }) {
        for (const std::string_view after : {"", "    taken.clear()\n    _ = w[0].len\n"}) {
            const bool moved = call.contains("pass(take taken)");
            const std::string text =
                std::format("fn f(edit w: ViewMut<View<u8>>, take taken: Vec<u8>, take pair: Pair,"
                            " take held: Held, n: u8) {{\n    let local: [u8; 1] = [1]\n"
                            "    {}{}\n{}}}\n",
                            call.starts_with("stored") ? "_ = " : "", call, moved ? "" : after);
            EXPECT_EQ(found_in(text),
                      (Founds{{.line = 3, .at = std::string{call}, .code = "NX0202"}}))
                << text;
        }
    }
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<View<u8>>) {\n    let t: [u8; 1] = [1]\n    let v = t[..]\n"
                 "    store(w, v)\n}\n",
         .found = {{.line = 4, .at = "store(w, v)", .code = "NX0202"}}},
        // The result has it from the target, and is not refused again.
        {.text = "fn f(edit w: ViewMut<View<u8>>) -> View<u8> {\n    let t: [u8; 1] = [1]\n"
                 "    return stored(w, t)\n}\n",
         .found = {{.line = 3, .at = "stored(w, t)", .code = "NX0202"}}},
    });
    expect_clean({
        // The elements can hold none, and the array is copied from.
        "fn f(edit b: ViewMut<u8>) {\n    let t: [u8; 1] = [1]\n    store_byte(b, t)\n}\n",
        // A binding that owns nothing.
        "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<Vec<u8>>) {\n"
        "    let x: ViewMut<Vec<u8>> = p\n    store_first(w, x)\n}\n",
        "fn f(edit w: ViewMut<View<u8>>, take num: Num) {\n    store_of(w, num)\n}\n",
        // What the callee takes ends with it, so it cannot store a view of that.
        "fn store_none(edit w: ViewMut<View<u8>>, take b: Vec<u8>) { }\n"
        "fn f(edit w: ViewMut<View<u8>>, take b: Vec<u8>) {\n    store_none(w, take b)\n}\n",
    });
}

// The result is borrowed from the target as it is after the store.
TEST(OwnershipLoans, AResultBorrowedFromATargetHasWhatIsStoredThere) {
    expect_rejected({
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) -> usize {\n"
                 "    let v = stored(w, p[..])\n    p.clear()\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n"
                 "    view_n(stored(w, p[..]), empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "p", .code = "NX0201"}}},
        {.text = "fn f(edit w: ViewMut<View<u8>>, input: View<u8>, v: View<u8>) -> View<u8>"
                 " from input {\n    return stored(w, v)\n}\n",
         .found = {{.line = 2, .at = "return stored(w, v)", .code = "NX0205"}}},
    });
    // What is stored through a parameter is from then on what that one views.
    expect_clean({"fn f(edit w: ViewMut<View<u8>>, v: View<u8>) -> View<u8> from w {\n"
                  "    return stored(w, v)\n}\n"});
}

// ----- Signatures alone, and the rules together -----

// The callees stand after the caller, so nothing that is said of it moves.
TEST(OwnershipLoans, TheBodiesOfTheCalleesChangeNothingInTheirCaller) {
    constexpr std::string_view kCaller{
        "fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>, edit q: Vec<u8>,"
        " edit own: Own) -> usize {\n    let v = first(p)\n    p.clear()\n"
        "    keep(w, q)\n    q.clear()\n    let u = of_own(own)\n    own.b.clear()\n"
        "    let local: [u8; 1] = [1]\n    keep(w, local)\n    let x = first([local[0]])\n"
        "    return v.len + u.len\n}\n"
        "fn other(a: View<u8>, b: View<u8>) -> View<u8> from a {\n    return first(b)\n}\n"};
    const Founds expected{{.line = 3, .at = "p.clear", .code = "NX0201"},
                          {.line = 5, .at = "q.clear", .code = "NX0201"},
                          {.line = 7, .at = "own.b.clear", .code = "NX0201"},
                          {.line = 9, .at = "keep(w, local)", .code = "NX0202"},
                          {.line = 10, .at = "let x = first([local[0]])", .code = "NX0202"},
                          {.line = 14, .at = "return first(b)", .code = "NX0205"}};
    const auto with = [kCaller](std::string_view first, std::string_view keep,
                                std::string_view all) {
        return std::format("{}fn first(v: View<u8>) -> View<u8> {{ {} }}\n"
                           "fn keep(edit w: ViewMut<View<u8>>, v: View<u8>) {{ {} }}\n"
                           "struct Own: Bytes {{\n    b: Vec<u8>\n"
                           "    fn all() -> View<u8> {{ {} }}\n}}\n"
                           "fn of_own(own: Own) -> View<u8> from own {{ return own.all() }}\n",
                           kCaller, first, keep, all);
    };
    const std::string plain = with("return v", "w[0] = v", "return b");
    EXPECT_EQ(found_in(plain), expected);
    const Saids said = all_said(check(plain));
    // Nothing is borrowed, only a part is, or it is not known; and nothing is stored.
    for (const std::string& other :
         {with("return []", "w[0] = v", "return b"), with("return v[..0]", "w[0] = v", "return b"),
          with("return first(v)", "keep(w, v)", "return self.all()"),
          with("return v", "", "return []"), with("return v", "w[0] = v[..0]", "return b[1..]")}) {
        EXPECT_EQ(found_in(other), expected) << other;
        EXPECT_EQ(all_said(check(other)), said) << other;
    }
}

// Through a constraint only the interface is known. A method that borrows nothing conforms to it,
// and a call of that one by its own type has no loan.
TEST(OwnershipLoans, ACallThroughAConstraintHasTheOriginOfTheInterface) {
    constexpr std::string_view kLabel{
        "interface Label { fn label(p: Pair) -> View<u8> from p }\n"
        "struct Plain: Label {\n    n: u8\n    fn label(p: Pair) -> View<u8> { return [] }\n}\n"};

    struct Use {
        std::string_view rest;
        Founds through;
    };

    for (const auto& [rest, through] : {
             Use{.rest = "(t: X, edit p: Pair) -> usize {\n    let v = t.label(p)\n"
                         "    p.first.clear()\n    return v.len\n}\n",
                 .through = {{.line = 8, .at = "p.first.clear", .code = "NX0201"}}},
             Use{.rest = "(v: View<u8>, t: X, p: Pair) -> View<u8> {\n    return t.label(p)\n}\n",
                 .through = {{.line = 7, .at = "return t.label(p)", .code = "NX0205"}}},
             Use{.rest = "(v: View<u8>, t: X, take p: Pair) -> View<u8> {\n"
                         "    return t.label(p)\n}\n",
                 .through = {{.line = 7, .at = "return t.label(p)", .code = "NX0202"}}},
             // The receiver is not what the interface borrows from.
             Use{.rest = "(edit t: X, p: Pair) -> usize {\n    let v = t.label(p)\n    touch(t)\n"
                         "    return v.len\n}\n",
                 .through = {}},
         }) {
        const auto program = [&](std::string_view generic, std::string_view type) {
            std::string made{rest};
            made.replace(made.find('X'), 1, type);
            return std::format("{}fn f{}{}", kLabel, generic, made);
        };
        EXPECT_EQ(found_in(program("<X: Label>", "X")), through) << rest;
        EXPECT_EQ(found_in(program("", "Plain")), Founds{}) << rest;
    }
    // The receiver, where the interface borrows from it.
    EXPECT_EQ(found_in("fn f<T: Bytes>(edit t: T) -> usize {\n    let v = t.all()\n    touch(t)\n"
                       "    return v.len\n}\n"),
              (Founds{{.line = 3, .at = "t", .code = "NX0201"}}));
    EXPECT_EQ(found_in("fn f(edit t: Num) -> usize {\n    let v = t.all()\n    touch(t)\n"
                       "    return v.len\n}\n"),
              Founds{});
}

// A view that a call gives and may have stored is one reason to refuse an access, and is counted
// once.
TEST(OwnershipLoans, WhatACallGivesAndStoresHasOneReport) {
    constexpr std::string_view kProgram{
        "fn both(edit a: ViewMut<View<u8>>, v: View<u8>, edit b: ViewMut<View<u8>>, u: View<u8>)"
        " -> View<u8> from a {{ return a[0] }}\n"
        "fn f(edit w: ViewMut<View<u8>>, edit z: ViewMut<View<u8>>, edit p: Vec<u8>,"
        " n: u8) {{\n    let t: [u8; 1] = [1]\n    {}\n}}\n"};

    struct Use {
        std::string_view text;
        Found found;
    };

    for (const auto& [text, found] : {
             Use{.text = "let v = stored(w, p[..])\n    p.clear()\n    _ = v.len\n    _ = w.len",
                 .found = {.line = 5, .at = "p.clear", .code = "NX0201"}},
             Use{.text = "let v = stored(w, p)\n    store(z, v)\n    p.clear()\n    _ = z.len",
                 .found = {.line = 6, .at = "p.clear", .code = "NX0201"}},
             Use{.text = "let v = both(w, p, z, p)\n    p.clear()\n    _ = v.len",
                 .found = {.line = 5, .at = "p.clear", .code = "NX0201"}},
             Use{.text = "view_n(stored(w, p), empty_out(p))",
                 .found = {.line = 4, .at = "p", .code = "NX0201"}},
             Use{.text = "append_view(p, stored(w, p))",
                 .found = {.line = 4, .at = "p", .code = "NX0201"}},
             Use{.text = "let v = stored(w, t)\n    _ = v.len",
                 .found = {.line = 4, .at = "stored(w, t)", .code = "NX0202"}},
             Use{.text = "let v = stored(w, [n])\n    _ = v.len",
                 .found = {.line = 4, .at = "stored(w, [n])", .code = "NX0202"}},
             Use{.text = "_ = both(w, t, z, t)",
                 .found = {.line = 4, .at = "both(w, t, z, t)", .code = "NX0202"}},
             Use{.text = "var v: View<u8> = []\n    {\n        let s: [u8; 1] = [1]\n"
                         "        v = stored(w, s)\n    }\n    _ = v.len",
                 .found = {.line = 7, .at = "stored(w, s)", .code = "NX0202"}},
         }) {
        const std::string program = std::format(kProgram, text);
        EXPECT_EQ(found_in(program), Founds{found}) << text;
        // With no word of further errors.
        EXPECT_EQ(found_in(program, 1), Founds{found}) << text;
    }
}

// What ADR 0006 asks to be verified, where no other test has it.
TEST(OwnershipLoans, TheScratchOfAParserIsReusedWhileItsFieldIsLive) {
    constexpr std::string_view kSelect{
        "fn select_field(input: View<u8>, edit scratch: Vec<u8>) -> View<u8> from input"
        " throws(E) {\n    if input.len == 0 {\n        throw .bad\n    }\n    scratch.clear()\n"
        "    return input[1..]\n}\n"
        "fn run(edit input: Vec<u8>, edit scratch: Vec<u8>) -> usize throws(E) {\n"
        "    let field = select_field(input, scratch)?\n"};
    EXPECT_EQ(found_in(std::format("{}    scratch.clear()\n    return field.len\n}}\n", kSelect)),
              Founds{});
    EXPECT_EQ(found_in(std::format("{}    input.clear()\n    return field.len\n}}\n", kSelect)),
              (Founds{{.line = 10, .at = "input.clear", .code = "NX0201"}}));
}

TEST(OwnershipLoans, TheOriginIsCheckedAtAReturnOnTheErrorPath) {
    constexpr std::string_view kProgram{
        "fn f(a: View<u8>, b: View<u8>, take p: Vec<u8>) -> View<u8> from a throws(E) {{\n"
        "    if a.len == 0 {{\n        throw .bad\n    }}\n"
        "    let v = payload(a) catch |_e| {{\n        return {}\n    }}\n    return v\n}}\n"};
    EXPECT_EQ(found_in(std::format(kProgram, "a[..1]")), Founds{});
    EXPECT_EQ(found_in(std::format(kProgram, "[]")), Founds{});
    EXPECT_EQ(found_in(std::format(kProgram, "b")),
              (Founds{{.line = 6, .at = "return b", .code = "NX0205"}}));
    EXPECT_EQ(found_in(std::format(kProgram, "payload(b)?")),
              (Founds{{.line = 6, .at = "return payload(b)?", .code = "NX0205"}}));
    EXPECT_EQ(found_in(std::format(kProgram, "p")),
              (Founds{{.line = 6, .at = "return p", .code = "NX0202"}}));
}

TEST(OwnershipLoans, AFunctionWithNothingToBorrowReturnsStringLiterals) {
    expect_clean({
        "fn unit() -> str {\n    return \"ms\"\n}\n",
        "enum Cause { missing, short }\nfn name(c: Cause) -> str {\n"
        "    return match c { .missing => \"missing\", .short => \"short\" }\n}\n",
    });
}

// ----- With the other checkers -----

// It is reported at the edit or the move, wherever the view stands (reference, Edit exclusivity).
TEST(OwnershipLoans, AConflictThatANamedViewSuppliesIsNotGivenAnotherCode) {
    expect_rejected({
        {.text = "fn f(edit p: Vec<u8>) -> u8 {\n    let v: View<u8> = p\n"
                 "    return v[empty_out(p)]\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    let v: View<u8> = p\n    append_view(p, v)\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        {.text = "fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n    write_both(w, p)\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"}}},
        // The mention of p is no binding.
        {.text = "fn f(edit p: Vec<u8>) {\n    let v: View<u8> = p\n    _ = v.len\n"
                 "    append_view(p, p)\n}\n",
         .found = {{.line = 4, .at = "p", .code = "NX0204"}}},
    });
}

TEST(OwnershipLoans, AMoveThatIsRejectedConflictsWithNothing) {
    expect_rejected({
        {.text = "fn f(edit first: Vec<u8>) {\n    resize(first, consume_len(take first))\n}\n",
         .found = {{.line = 2, .at = "first", .code = "NX0211"}}},
        {.text = "fn f(take pairs: Vec<Pair>) {\n"
                 "    resize(pairs[0].first, consume_len(take pairs[0].first))\n}\n",
         .found = {{.line = 2, .at = "pairs[0].first", .code = "NX0210"}}},
        // Nor with a view that is live there.
        {.text = "fn f(edit p: Vec<u8>) -> usize {\n    let v: View<u8> = p\n"
                 "    _ = consume_len(take p)\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0211"}}},
    });
}

// A live view comes after what may not be changed at all, and before a use after a move. A read of
// what was moved is that, and no read under a ViewMut.
TEST(OwnershipLoans, OneAccessUnderALiveViewHasOneReport) {
    expect_rejected({
        {.text = "fn f(p: Vec<u8>) -> usize {\n    let v: View<u8> = p\n    p.clear()\n"
                 "    return v.len\n}\n",
         .found = {{.line = 3, .at = "p.clear", .code = "NX0207"}}},
        {.text = "fn f(take p: Vec<u8>) -> usize {\n    let v: View<u8> = p\n"
                 "    _ = consume_len(take p)\n    p.clear()\n    return v.len\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"},
                   {.line = 4, .at = "p.clear", .code = "NX0201"}}},
        {.text = "fn f(take p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n"
                 "    _ = consume_len(take p)\n    _ = peek_len(p)\n    w[0] = 1\n}\n",
         .found = {{.line = 3, .at = "p", .code = "NX0201"},
                   {.line = 4, .at = "p", .code = "NX0203"}}},
    });
}

// The read of an argument that also conflicts with an edit argument is under the ViewMut first (ADR
// 0019), whatever is made of it. Without the ViewMut it is the conflict of the arguments.
TEST(OwnershipLoans, AReadArgumentUnderALiveViewMutHasOneReport) {
    constexpr std::string_view kProgram{"fn f(edit p: Vec<u8>, o: Option<usize>) {{\n"
                                        "    let w: ViewMut<u8> = p\n    {}\n    {}\n}}\n"};

    struct Call {
        std::string_view text;
        std::string_view second;
        std::size_t reads{};
    };

    for (const auto& [text, second, reads] :
         {Call{.text = "append(p, p)", .second = "p", .reads = 1},
          Call{.text = "append_view(p, p)", .second = "p", .reads = 1},
          Call{.text = "append_view(p, p[1..])", .second = "p[1..]", .reads = 1},
          Call{.text = "append_view(p, match o { .some(_) => p[..1], .none => p[1..] })",
               .second = "match o { .some(_) => p[..1], .none => p[1..] }",
               .reads = 2}}) {
        Founds live{{.line = 3, .at = "p", .code = "NX0201"}};
        live.insert(live.end(), reads, {.line = 3, .at = "p", .code = "NX0209"});
        EXPECT_EQ(found_in(std::format(kProgram, text, "w[0] = 1")), live) << text;
        EXPECT_EQ(found_in(std::format(kProgram, text, "_ = p.len")),
                  (Founds{{.line = 3, .at = std::string{second}, .code = "NX0204"}}))
            << text;
    }
}

// A move that a live view replaces is not counted past the limit, however many there are.
TEST(OwnershipLoans, TheLimitCountsWhatIsLeftUnderLiveViews) {
    constexpr std::size_t kOwners = 20;
    std::string text = "fn f(n: usize";
    std::string views;
    std::string moves;
    for (std::size_t at = 0; at < kOwners; ++at) {
        std::format_to(std::back_inserter(text), ", take b{}: Vec<u8>", at);
        std::format_to(std::back_inserter(views), "    let v{0}: View<u8> = b{0}\n", at);
        std::format_to(std::back_inserter(moves),
                       "        _ = consume_len(take b{0})\n        _ = v{0}.len\n", at);
    }
    std::format_to(std::back_inserter(text), ") {{\n{}    for _ in 0..n {{\n{}    }}\n}}\n", views,
                   moves);
    for (const std::size_t limit : {1U, 5U}) {
        const Checked limited = check(text, limit);
        ASSERT_EQ(limited.diagnostics.size(), limit + 1) << limit;
        EXPECT_EQ(limited.diagnostics.front().code.text(), "NX0201");
        EXPECT_EQ(limited.diagnostics.back().message,
                  std::format("{} further errors were not reported", kOwners - limit));
    }
}

// The moves are worked out up to 256 past the limit. One past that is counted beside the report
// that would have replaced it, so here the note has 342 errors and not the 299 that are left out.
// ADR 0020 allows this (docs/decisions/0020-loan-checking.md, line 30, "Merge").
TEST(OwnershipLoans, TheNoteCountsAMovePast256ConflictsBesideItsReport) {
    constexpr std::size_t kOwners = 300;
    std::string parameters = "n: usize, edit q: Vec<u8>";
    std::string views;
    std::string moves;
    std::string used;
    std::string conflicts;
    for (std::size_t at = 0; at < kOwners; ++at) {
        std::format_to(std::back_inserter(parameters), ", take b{}: Vec<u8>", at);
        std::format_to(std::back_inserter(views), "    let v{0}: View<u8> = b{0}\n", at);
        std::format_to(std::back_inserter(moves),
                       "        _ = consume_len(take b{0})\n        _ = v{0}.len\n", at);
        std::format_to(std::back_inserter(used),
                       "    _ = consume_len(take b{0})\n    _ = consume_len(take b{0})\n", at);
        conflicts += "    exchange(q, q)\n";
    }
    const std::string apart = std::format("fn f({}) {{\n{}{}}}\n", parameters, used, conflicts);
    const std::string replaced = std::format("fn f({}) {{\n{}    for _ in 0..n {{\n{}    }}\n}}\n",
                                             parameters, views, moves);

    struct Limited {
        std::string_view text;
        Founds found;
        std::string_view note;
    };

    for (const auto& [text, found, note] :
         {Limited{.text = apart,
                  .found = {{.line = 3, .at = "b0", .code = "NX0203"},
                            {.line = 5, .at = "b1", .code = "NX0105"}},
                  .note = "599 further errors were not reported"},
          Limited{.text = replaced,
                  .found = {{.line = 303, .at = "b0", .code = "NX0201"},
                            {.line = 305, .at = "b1", .code = "NX0105"}},
                  .note = "342 further errors were not reported"}}) {
        EXPECT_EQ(found_in(text, 1), found);
        const Checked limited = check(text, 1);
        ASSERT_EQ(limited.diagnostics.size(), 2U);
        EXPECT_EQ(limited.diagnostics.back().message, note);
    }
}

// ----- With the order and the limit of a whole check -----

// The reports of a check at a limit, and the last message where that is the note.
void expect_limited(const analysis_fixture::Typed& typed, std::size_t limit,
                    const std::vector<names_fixture::Reported>& expected, std::string_view note) {
    const auto found = ownership::check(typed.checked.map, typed.checked.package,
                                        typed.checked.resolution, typed.analysis, limit);
    ASSERT_TRUE(found) << found.error();
    EXPECT_EQ(names_fixture::reported_of(typed.checked, *found), expected) << limit;
    if (!note.empty()) {
        ASSERT_FALSE(found->empty());
        EXPECT_EQ(found->back().message, note) << limit;
    }
}

// The modules are checked in the order of the package, and each has a checker of its own here. The
// note counts what both left out, and stands at the first of those.
TEST(OwnershipLoans, TheLimitCountsAcrossModulesAndCheckers) {
    const analysis_fixture::Typed typed =
        analysis_fixture::type_check({{.path = "main",
                                       .text = "import util\n"
                                               "fn f(edit p: Vec<u8>) -> usize {\n"
                                               "    let v = p[..2]\n"
                                               "    p.clear()\n"
                                               "    return v.len\n"
                                               "}\n"
                                               "fn g() {\n"
                                               "    let n: usize = 0\n"
                                               "    n = 1\n"
                                               "}\n"},
                                      {.path = "util",
                                       .text = "pub fn eat(take a: Vec<u8>) {}\n"
                                               "pub fn h(take a: Vec<u8>) {\n"
                                               "    eat(take a)\n"
                                               "    eat(take a)\n"
                                               "}\n"}});
    ASSERT_TRUE(typed.checked.resolution.diagnostics.empty() && typed.analysis.diagnostics.empty());

    struct Limited {
        std::size_t limit{};
        std::vector<names_fixture::Reported> found;
        std::string note;
    };

    const names_fixture::Reported viewed{.code = "NX0201", .module = "main", .line = 4};
    const names_fixture::Reported fixed{.code = "NX0207", .module = "main", .line = 9};
    const names_fixture::Reported moved{.code = "NX0203", .module = "util", .line = 4};
    const auto note_at = [](std::string module, std::uint64_t line) {
        return names_fixture::Reported{.code = "NX0105", .module = std::move(module), .line = line};
    };
    for (const auto& [limit, expected, note] :
         {Limited{.limit = 1,
                  .found = {viewed, note_at("main", 9)},
                  .note = "2 further errors were not reported"},
          Limited{.limit = 2,
                  .found = {viewed, fixed, note_at("util", 4)},
                  .note = "1 further error was not reported"},
          Limited{.limit = nex::kNoDiagnosticLimit, .found = {viewed, fixed, moved}, .note = {}}}) {
        expect_limited(typed, limit, expected, note);
    }
}

// Each report has its own places, and the limit cuts between two that are explained.
TEST(OwnershipLoans, OneFunctionExplainsEveryKindOfLiveAndLateView) {
    constexpr std::string_view kProgram{
        "fn f(a: View<u8>, b: View<u8>, edit p: Vec<u8>, edit q: Vec<u8>)"
        " -> View<u8> from a {\n"
        "    if a.len == 0 {\n"
        "        return b[1..]\n"
        "    }\n"
        "    let v = p[..2]\n"
        "    p.clear()\n"
        "    _ = v.len\n"
        "    var x = a\n"
        "    {\n"
        "        let t: [u8; 1] = [1]\n"
        "        x = t[..]\n"
        "    }\n"
        "    _ = x.len\n"
        "    let w: ViewMut<u8> = q\n"
        "    _ = q.len\n"
        "    w[0] = 1\n"
        "    return a\n"
        "}\n"};
    const Saids first_two{
        {.at = "return b[1..]", .message = "the result holds a view of `b`, but its origin is `a`"},
        {.at = "b", .message = "`b` is declared here"},
        {.at = "p.clear", .message = "`p` is edited while `v` holds a view of it"},
        {.at = "p[..2]", .message = "the view starts here"},
        {.at = "v.len", .message = "`v` is last used here"}};
    Saids all = first_two;
    all.append_range(
        Saids{{.at = "x.len", .message = "`x` holds a view of `t`, which ended with its block"},
              {.at = "t", .message = "`t` is declared here"},
              {.at = "t[..]", .message = "the view starts here"},
              {.at = "q.len", .message = "`q` is read while `w` holds an exclusive view of it"},
              {.at = "q", .message = "the view starts here"},
              {.at = "w", .message = "`w` is last used here"}});
    const Checked unlimited = check(kProgram, nex::kNoDiagnosticLimit);
    EXPECT_EQ(all_said(unlimited), all);
    // Several of the texts stand more than once in the program, so each place is told apart.
    EXPECT_EQ(all_placed(unlimited), (std::vector<Position>{{3, 9},
                                                            {1, 19},
                                                            {6, 5},
                                                            {5, 13},
                                                            {7, 9},
                                                            {13, 9},
                                                            {10, 13},
                                                            {11, 13},
                                                            {15, 9},
                                                            {14, 26},
                                                            {16, 5}}));
    Saids cut = first_two;
    cut.push_back({.at = "x.len", .message = "2 further errors were not reported"});
    EXPECT_EQ(all_said(check(kProgram, 2)), cut);
    EXPECT_EQ(found_in(kProgram), (Founds{{.line = 3, .at = "return b[1..]", .code = "NX0205"},
                                          {.line = 6, .at = "p.clear", .code = "NX0201"},
                                          {.line = 13, .at = "x.len", .code = "NX0202"},
                                          {.line = 15, .at = "q.len", .code = "NX0209"}}));
}

// A move and a conflict begin at one byte and end apart. The move comes first, and the note has the
// whole span of the first that is left out.
TEST(OwnershipLoans, TheNoteHasTheSpanOfTheFirstOfTwoThatBeginTogether) {
    constexpr std::string_view kProgram{"fn f(take p: Vec<u8>, edit q: Vec<u8>) {\n"
                                        "    exchange(q, q)\n"
                                        "    _ = consume_len(take p)\n"
                                        "    put(q[0], p.len + empty_out(q))\n"
                                        "}\n"};
    const Found first{.line = 2, .at = "q", .code = "NX0204"};
    const Found moved{.line = 4, .at = "p.len", .code = "NX0203"};
    const Found lent{.line = 4, .at = "p.len + empty_out(q)", .code = "NX0204"};
    EXPECT_EQ(found_in(kProgram), (Founds{first, moved, lent}));
    EXPECT_EQ(found_in(kProgram, 1), (Founds{first, {.line = 4, .at = "p.len", .code = "NX0105"}}));
    EXPECT_EQ(found_in(kProgram, 2),
              (Founds{first, moved, {.line = 4, .at = "p.len + empty_out(q)", .code = "NX0105"}}));
}

TEST(OwnershipLoans, WhatIsNotMutableComesBeforeAConflict) {
    expect_rejected({
        {.text = "fn f(p: Vec<u8>) {\n    exchange(p, p)\n}\n",
         .found = {{.line = 2, .at = "p", .code = "NX0207"},
                   {.line = 2, .at = "p", .code = "NX0207"}}},
        // The conflict would be reported at the call around the access, which is the same access.
        {.text = "fn f(p: Vec<u8>) {\n    read_n(p, empty_out(p))\n}\n",
         .found = {{.line = 2, .at = "p", .code = "NX0207"}}},
    });
}

TEST(OwnershipLoans, OneMoveUnderALoanInALoopHasOneReport) {
    constexpr std::string_view kProgram{"fn f(take p: Vec<u8>, edit q: Vec<u8>, n: usize) {\n"
                                        "    for _ in 0..n {\n        exchange(q, q)\n"
                                        "        resize(p, consume_len(take p))\n    }\n}\n"};
    const Founds all{{.line = 3, .at = "q", .code = "NX0204"},
                     {.line = 4, .at = "consume_len(take p)", .code = "NX0203"}};
    EXPECT_EQ(found_in(kProgram), all);
    // The one that is dropped is not counted past the limit.
    const Checked limited = check(kProgram, 1);
    ASSERT_EQ(limited.diagnostics.size(), 2U);
    EXPECT_EQ(limited.diagnostics.back().code.text(), "NX0105");
    EXPECT_EQ(limited.diagnostics.back().message, "1 further error was not reported");
}

// A use of what was moved comes before a conflict of two arguments.
TEST(OwnershipLoans, AMovedArgumentIsReportedAsMoved) {
    expect_rejected({{.text = "fn three(a: Vec<u8>, take b: Vec<u8>, edit c: Vec<u8>) { }\n"
                              "fn f(take p: Vec<u8>) {\n    three(p, take p, p)\n}\n",
                      .found = {{.line = 3, .at = "p", .code = "NX0204"},
                                {.line = 3, .at = "p", .code = "NX0203"}}}});
}

// ----- What a report says -----

TEST(OwnershipLoans, AReportNamesTheRootTheLoanAndTheAccess) {
    const Checked twice =
        check("fn f(edit pair: Pair) {\n    exchange(pair.first, pair.second)\n}\n");
    ASSERT_EQ(twice.diagnostics.size(), 1U);
    EXPECT_EQ(twice.diagnostics[0].message,
              "two arguments of `exchange` use `pair`, and one of them may change it");
    ASSERT_EQ(twice.diagnostics[0].related.size(), 1U);
    EXPECT_EQ(text_at(twice, twice.diagnostics[0].related[0].span), "pair.first");
    EXPECT_EQ(twice.diagnostics[0].related[0].message, "the other argument is here");

    const Checked nested = check("fn f(edit p: Vec<u8>) {\n    put(p[0], empty_out(p))\n}\n");
    ASSERT_EQ(nested.diagnostics.size(), 1U);
    EXPECT_EQ(nested.diagnostics[0].message, "`p` is edited while it is lent");
    ASSERT_EQ(nested.diagnostics[0].related.size(), 2U);
    EXPECT_EQ(text_at(nested, nested.diagnostics[0].related[0].span), "p[0]");
    EXPECT_EQ(nested.diagnostics[0].related[0].message, "lent here, to `put`");
    EXPECT_EQ(text_at(nested, nested.diagnostics[0].related[1].span), "p");
    EXPECT_EQ(nested.diagnostics[0].related[1].message, "edited here");

    const Checked moved = check("fn f(take p: Vec<u8>) {\n    p[0] = consume_byte(take p)\n}\n");
    ASSERT_EQ(moved.diagnostics.size(), 1U);
    EXPECT_EQ(moved.diagnostics[0].message, "`p` is moved while it is lent");
    ASSERT_EQ(moved.diagnostics[0].related.size(), 2U);
    EXPECT_EQ(moved.diagnostics[0].related[0].message, "lent here");
    EXPECT_EQ(moved.diagnostics[0].related[1].message, "moved here");
}

TEST(OwnershipLoans, ALiveViewIsNamedWithItsStartAndItsLastUse) {
    EXPECT_EQ(said_of("fn f(edit p: Vec<u8>) -> usize {\n    let a = p[..2]\n"
                      "    let v = a[1..]\n    p.clear()\n    _ = v[0]\n    return v.len\n}\n"),
              (Saids{{.at = "p.clear", .message = "`p` is edited while `v` holds a view of it"},
                     {.at = "p[..2]", .message = "the view starts here"},
                     {.at = "v.len", .message = "`v` is last used here"}}));
    EXPECT_EQ(
        said_of("fn f(take p: Vec<u8>, n: usize) {\n    let v: View<u8> = p\n"
                "    for _ in 0..n {\n        _ = v.len\n        p.clear()\n    }\n}\n"),
        (Saids{{.at = "p.clear", .message = "`p` is edited while `v` holds a view of it"},
               {.at = "p", .message = "the view starts here"},
               {.at = "v.len", .message = "`v` is last used here, on a later pass of the loop"}}));
    // The last use on the way from the move, and not one that a new view has.
    EXPECT_EQ(
        said_of("fn f(take p: Vec<u8>, q: Vec<u8>) -> usize {\n"
                "    var v = p[..2]\n    _ = consume_len(take p)\n    _ = v[1]\n    v = q[..]\n"
                "    return v.len\n}\n"),
        (Saids{{.at = "p", .message = "`p` is moved while `v` holds a view of it"},
               {.at = "p[..2]", .message = "the view starts here"},
               {.at = "v", .message = "`v` is last used here"}}));
    // The view that waits for the edit is used by what it waits for.
    EXPECT_EQ(said_of("fn f(edit p: Vec<u8>) -> u8 {\n    let v: View<u8> = p\n"
                      "    return v[empty_out(p)]\n}\n"),
              (Saids{{.at = "p", .message = "`p` is edited while `v` holds a view of it"},
                     {.at = "p", .message = "the view starts here"},
                     {.at = "v[empty_out(p)]", .message = "`v` is last used here"}}));
    EXPECT_EQ(said_of("fn f(edit p: Vec<u8>) {\n    let v: View<u8> = p\n"
                      "    append_view(p, v)\n}\n"),
              (Saids{{.at = "p", .message = "`p` is edited while `v` holds a view of it"},
                     {.at = "p", .message = "the view starts here"},
                     {.at = "v", .message = "`v` is last used here"}}));
    EXPECT_EQ(
        said_of("fn f(edit p: Vec<u8>) {\n    let w: ViewMut<u8> = p\n"
                "    _ = p.len\n    w[0] = 1\n}\n"),
        (Saids{{.at = "p.len", .message = "`p` is read while `w` holds an exclusive view of it"},
               {.at = "p", .message = "the view starts here"},
               {.at = "w", .message = "`w` is last used here"}}));
}

// A later use in the function is what is shown where there is one.
TEST(OwnershipLoans, AViewThatTheCallerIsLeftWithIsShownAtTheParameter) {
    EXPECT_EQ(
        said_of("fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    w[0] = p[..]\n"
                "    p.clear()\n}\n"),
        (Saids{{.at = "p.clear", .message = "`p` is edited while `w` holds a view of it"},
               {.at = "p[..]", .message = "the view starts here"},
               {.at = "w", .message = "the caller still has what `w` views after the return"}}));
    // The one that the view was stored through, and not the last one that is stored through.
    EXPECT_EQ(
        said_of("fn f(edit o: ViewMut<View<u8>>, edit u: ViewMut<View<u8>>, edit p: Vec<u8>,"
                " q: Vec<u8>) {\n    let w = again(o)\n    let x = w\n    x[0] = p[..]\n"
                "    u[0] = q[..]\n    p.clear()\n}\n"),
        (Saids{{.at = "p.clear", .message = "`p` is edited while `x` holds a view of it"},
               {.at = "p[..]", .message = "the view starts here"},
               {.at = "x", .message = "the caller still has what `x` views after the return"}}));
    EXPECT_EQ(said_of("fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) -> usize {\n"
                      "    w[0] = p[..]\n    p.clear()\n    return w.len\n}\n"),
              (Saids{{.at = "p.clear", .message = "`p` is edited while `w` holds a view of it"},
                     {.at = "p[..]", .message = "the view starts here"},
                     {.at = "w.len", .message = "`w` is last used here"}}));
}

TEST(OwnershipLoans, AViewThatOutlivesItsOwnerIsShownWithTheOwnerAndItsStart) {
    EXPECT_EQ(said_of("fn f() -> View<u8> {\n    let local: [u8; 1] = [0]\n    let v = local[..]\n"
                      "    return v\n}\n"),
              (Saids{{.at = "return v", .message = "a view of `local` outlives the function"},
                     {.at = "local", .message = "`local` is declared here"},
                     {.at = "local[..]", .message = "the view starts here"}}));
    EXPECT_EQ(
        said_of("fn f(take b: Vec<u8>) {\n    let v = pass(take b)[..1]\n}\n"),
        (Saids{{.at = "let v = pass(take b)[..1]",
                .message = "`v` is given a view of a temporary, which ends with its statement"},
               {.at = "pass(take b)", .message = "the temporary is made here"},
               {.at = "pass(take b)[..1]", .message = "the view starts here"}}));
    EXPECT_EQ(said_of("fn f(n: u8) -> View<u8> {\n    return [n]\n}\n"),
              (Saids{{.at = "return [n]", .message = "a view of a temporary outlives the function"},
                     {.at = "[n]", .message = "the temporary is made here"},
                     {.at = "[n]", .message = "the view starts here"}}));
    EXPECT_EQ(
        said_of("fn f(p: Vec<u8>) {\n    var v: View<u8> = p\n    {\n"
                "        let tmp: [u8; 1] = [1]\n        v = tmp[..]\n    }\n"
                "    _ = v.len\n}\n"),
        (Saids{{.at = "v.len", .message = "`v` holds a view of `tmp`, which ended with its block"},
               {.at = "tmp", .message = "`tmp` is declared here"},
               {.at = "tmp[..]", .message = "the view starts here"}}));
    EXPECT_EQ(said_of("fn mk(n: u8) -> Result<View<u8>, [u8; 1]> { return .err([n]) }\n"
                      "fn f() -> usize {\n    let v = mk(1) catch |e| e[..]\n"
                      "    return v.len\n}\n"),
              (Saids{{.at = "mk(1) catch |e| e[..]",
                      .message = "this value holds a view of `e`, which ended with its block"},
                     {.at = "e", .message = "`e` is declared here"},
                     {.at = "e[..]", .message = "the view starts here"}}));
    EXPECT_EQ(
        said_of("fn f(take p: Vec<u8>, take q: Vec<u8>, o: Option<usize>) -> usize {\n"
                "    let v = (match o { .some(_) => p, .none => q })[..1]\n"
                "    return v.len\n}\n"),
        (Saids{{.at = "let v = (match o { .some(_) => p, .none => q })[..1]",
                .message = "`v` is given a view of a temporary, which ends with its statement"},
               {.at = "match o { .some(_) => p, .none => q }",
                .message = "the temporary is made here"},
               {.at = "(match o { .some(_) => p, .none => q })[..1]",
                .message = "the view starts here"}}));
}

TEST(OwnershipLoans, AViewOfAnotherOriginIsShownWithItsOwnerAndItsStart) {
    EXPECT_EQ(said_of("fn f(input: View<u8>, edit scratch: Vec<u8>) -> View<u8> from input {\n"
                      "    let v = scratch[..1]\n    return v\n}\n"),
              (Saids{{.at = "return v",
                      .message = "the result holds a view of `scratch`, but its origin is `input`"},
                     {.at = "scratch", .message = "`scratch` is declared here"},
                     {.at = "scratch[..1]", .message = "the view starts here"}}));
    // What a view is of starts at the caller. The first of the parameters is named.
    EXPECT_EQ(said_of("struct S {\n    b: Vec<u8>,\n"
                      "    fn f(c: View<u8>, a: View<u8>, o: Option<u8>) -> View<u8> from self {\n"
                      "        return match o { .some(_) => a, .none => c }\n    }\n}\n"),
              (Saids{{.at = "return match o { .some(_) => a, .none => c }",
                      .message = "the result holds a view of `c`, but its origin is `self`"},
                     {.at = "c", .message = "`c` is declared here"}}));
    EXPECT_EQ(said_of("fn f(pair: Pair) -> View<u8> {\n    return pair.first\n}\n"),
              (Saids{{.at = "return pair.first",
                      .message = "the result holds a view of `pair`, but the signature gives it no "
                                 "origin"},
                     {.at = "pair", .message = "`pair` is declared here"},
                     {.at = "pair.first", .message = "the view starts here"}}));
}

TEST(OwnershipLoans, AViewThatACallMayStoreIsShownWithItsTargetAndItsStart) {
    EXPECT_EQ(
        said_of("fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    store(w, p[..1])\n"
                "    p.clear()\n}\n"),
        (Saids{{.at = "p.clear", .message = "`p` is edited while `w` holds a view of it"},
               {.at = "p[..1]", .message = "the view starts here"},
               {.at = "w", .message = "the caller still has what `w` views after the return"}}));
    // An owner is borrowed where it is passed.
    EXPECT_EQ(
        said_of("fn f(edit w: ViewMut<View<u8>>, edit p: Vec<u8>) {\n    store_all(w, p)\n"
                "    p.clear()\n}\n"),
        (Saids{{.at = "p.clear", .message = "`p` is edited while `w` holds a view of it"},
               {.at = "p", .message = "the view starts here"},
               {.at = "w", .message = "the caller still has what `w` views after the return"}}));
    EXPECT_EQ(said_of("fn f(edit w: ViewMut<View<u8>>) {\n    let t: [u8; 1] = [1]\n"
                      "    let v = t[..]\n    store(w, v)\n}\n"),
              (Saids{{.at = "store(w, v)", .message = "a view of `t` outlives the function"},
                     {.at = "t", .message = "`t` is declared here"},
                     {.at = "t[..]", .message = "the view starts here"}}));
    EXPECT_EQ(said_of("fn f(edit w: ViewMut<View<u8>>, take b: Vec<u8>) {\n"
                      "    store_all(w, pass(take b))\n}\n"),
              (Saids{{.at = "store_all(w, pass(take b))",
                      .message = "a view of a temporary outlives the function"},
                     {.at = "pass(take b)", .message = "the temporary is made here"},
                     {.at = "pass(take b)", .message = "the view starts here"}}));
}

TEST(OwnershipLoans, AViewThatACallGivesStartsAtTheCall) {
    EXPECT_EQ(said_of("fn f(edit p: Vec<u8>) -> usize {\n    let v = head(p)\n    p.clear()\n"
                      "    return v.len\n}\n"),
              (Saids{{.at = "p.clear", .message = "`p` is edited while `v` holds a view of it"},
                     {.at = "p", .message = "the view starts here"},
                     {.at = "v.len", .message = "`v` is last used here"}}));
    EXPECT_EQ(said_of("fn f(edit p: Vec<u8>) -> usize {\n    let v = whole(p)\n    p.clear()\n"
                      "    return v.len\n}\n"),
              (Saids{{.at = "p.clear", .message = "`p` is edited while `v` holds a view of it"},
                     {.at = "whole(p)", .message = "the view starts here"},
                     {.at = "v.len", .message = "`v` is last used here"}}));
    EXPECT_EQ(
        said_of("fn f(take b: Vec<u8>) {\n    let v = whole(pass(take b))\n}\n"),
        (Saids{{.at = "let v = whole(pass(take b))",
                .message = "`v` is given a view of a temporary, which ends with its statement"},
               {.at = "pass(take b)", .message = "the temporary is made here"},
               {.at = "whole(pass(take b))", .message = "the view starts here"}}));
}

// ----- Field moves (ADR 0055, row 17) -----

// The code and the text of each conflict of f.
[[nodiscard]] std::vector<std::string> conflicts_with_fields(std::string_view program) {
    const std::string text = std::format("{}{}", kHelpers, program);
    const flow_fixture::Lowered made = flow_fixture::lowered({{.path = "main", .text = text}});
    const nex::analysis::flow::Graph* graph = flow_fixture::graph_of(made, "f");
    if (graph == nullptr) {
        ADD_FAILURE() << "no graph of f\n" << program;
        return {};
    }
    const ownership::detail::GraphFacts facts = ownership::detail::facts_of(*graph);
    ownership::detail::Loans loans{*graph,
                                   made.typed.analysis,
                                   made.typed.checked.resolution,
                                   facts,
                                   ownership::detail::Classify::no,
                                   {.with_drop_block = {}}};
    std::vector<std::string> found;
    for (const ownership::detail::Violation& violation : loans.conflicts()) {
        found.push_back(
            std::format("{} {}", violation.code.text(),
                        text.substr(violation.at.begin, violation.at.end - violation.at.begin)));
    }
    return found;
}

using Conflicts = std::vector<std::string>;

TEST(OwnershipLoans, AFieldMoveMovesTheWholeOwnerUnderALiveView) {
    // The view is of the other field.
    EXPECT_EQ(conflicts_with_fields("fn f(take pair: Pair) {\n"
                                    "    let v: View<u8> = pair.second\n"
                                    "    let out = consume_len(take pair.first)\n"
                                    "    view_n(v, 1)\n"
                                    "}\n"),
              Conflicts{"NX0201 pair.first"});
}

TEST(OwnershipLoans, AFieldMoveWhileTheOwnerIsLentToAnArgument) {
    EXPECT_EQ(conflicts_with_fields(
                  "fn f(take pair: Pair) { give(edit pair.second, take pair.first) }\n"),
              Conflicts{"NX0204 pair.first"});
    EXPECT_EQ(conflicts_with_fields("fn f(take pair: Pair) {\n"
                                    "    resize(edit pair.second, consume_len(take pair.first))\n"
                                    "}\n"),
              Conflicts{"NX0203 consume_len(take pair.first)"});
}

// The move carries the path of its field, which only tells the conservative refusals apart.
TEST(OwnershipLoans, AFieldMoveBesideAViewOfAnotherFieldIsConservative) {
    for (const auto& [viewed, conservative] :
         {std::pair{"second", true}, std::pair{"first", false}}) {
        const flow_fixture::Lowered made = flow_fixture::lowered(
            {{.path = "main",
              .text = std::format("{}fn f(take pair: Pair) {{\n"
                                  "    let v: View<u8> = pair.{}\n"
                                  "    let out = consume_len(take pair.first)\n"
                                  "    view_n(v, 1)\n"
                                  "}}\n",
                                  kHelpers, viewed)}});
        const nex::analysis::flow::Graph* graph = flow_fixture::graph_of(made, "f");
        ASSERT_NE(graph, nullptr);
        const ownership::detail::GraphFacts facts = ownership::detail::facts_of(*graph);
        ownership::detail::Loans loans{*graph,
                                       made.typed.analysis,
                                       made.typed.checked.resolution,
                                       facts,
                                       ownership::detail::Classify::yes,
                                       {.with_drop_block = {}}};
        const std::vector<ownership::detail::Violation> found = loans.conflicts();
        ASSERT_EQ(found.size(), 1U);
        EXPECT_EQ(found.front().code.text(), "NX0201");
        EXPECT_EQ(found.front().conservative, conservative) << viewed;
    }
}

// ----- Unpack (ADR 0056), written into a lowered graph -----

constexpr std::string_view kUnpacked{"fn boxed() -> Option<Vec<u8>> => boxed()\n"
                                     "fn made() -> Vec<u8> => made()\n"};

// The conflicts of f, whose arm takes its payload into w by an Unpack. With from_source, the one
// view that is read of q before it is read of that payload of the scrutinee instead.
[[nodiscard]] std::vector<std::string> conflicts_unpacked(std::string_view program,
                                                          bool from_source = false) {
    const std::string text = std::format("{}{}{}", kHelpers, kUnpacked, program);
    flow_fixture::Lowered made = flow_fixture::lowered({{.path = "main", .text = text}});
    nex::analysis::flow::Graph graph = flow_fixture::unpacked(made, "f", {"w"});
    if (from_source) {
        for (nex::analysis::flow::Block& block : graph.blocks) {
            for (nex::analysis::flow::Instruction& instruction : block.instructions) {
                auto* read = std::get_if<nex::analysis::flow::Read>(&instruction.data);
                if (read != nullptr && read->access == nex::analysis::flow::Access::view_read) {
                    const auto source =
                        std::ranges::find(graph.locals, nex::analysis::flow::LocalKind::scrutinee,
                                          &nex::analysis::flow::Local::kind);
                    read->place = {
                        .root = nex::analysis::flow::LocalId{.index = static_cast<std::uint32_t>(
                                                                 source - graph.locals.begin())},
                        .projections = {{.kind = nex::analysis::flow::ProjectionKind::payload,
                                         .name = "some"}}};
                }
            }
        }
    }
    const ownership::detail::GraphFacts facts = ownership::detail::facts_of(graph);
    ownership::detail::Loans loans{graph,
                                   made.typed.analysis,
                                   made.typed.checked.resolution,
                                   facts,
                                   ownership::detail::Classify::no,
                                   {.with_drop_block = {}}};
    std::vector<std::string> found;
    for (const ownership::detail::Violation& violation : loans.conflicts()) {
        found.push_back(
            std::format("{} {}", violation.code.text(),
                        text.substr(violation.at.begin, violation.at.end - violation.at.begin)));
    }
    return found;
}

TEST(OwnershipLoans, AnUnpackedViewMutKeepsItsSourceLent) {
    constexpr std::string_view kStart{"fn f(edit b: Vec<u8>, edit q: ViewMut<u8>) {\n"
                                      "    match maybe_mut(edit b) {\n"
                                      "        .some(_) => {\n"};
    constexpr std::string_view kEnd{"        }\n        .none => {}\n    }\n}\n"};
    EXPECT_EQ(conflicts_unpacked(std::format("{}let w: ViewMut<u8> = q\nb.clear()\n"
                                             "fill_n(edit w, 1)\n{}",
                                             kStart, kEnd)),
              Conflicts{"NX0201 b.clear"});
    EXPECT_EQ(conflicts_unpacked(std::format("{}let w: ViewMut<u8> = q\nfill_n(edit w, 1)\n"
                                             "b.clear()\n{}",
                                             kStart, kEnd)),
              Conflicts{});
}

// The binding has the views of the scrutinee, so it may not take one out of its owner's life.
TEST(OwnershipLoans, AnUnpackedViewOfALocalDoesNotLeaveTheFunction) {
    EXPECT_EQ(conflicts_unpacked("fn f(edit q: ViewMut<u8>) -> ViewMut<u8> {\n"
                                 "    var b = made()\n"
                                 "    match maybe_mut(edit b) {\n"
                                 "        .some(_) => {\n"
                                 "            let w: ViewMut<u8> = q\n"
                                 "            return w\n"
                                 "        }\n"
                                 "        .none => {}\n"
                                 "    }\n"
                                 "    return q\n"
                                 "}\n"),
              Conflicts{"NX0202 return w"});
}

TEST(OwnershipLoans, AnUnpackTakesItsSource) {
    EXPECT_EQ(conflicts_unpacked("fn f(q: Vec<u8>) {\n"
                                 "    match boxed() {\n"
                                 "        .some(_) => {\n"
                                 "            let v: View<u8> = q\n"
                                 "            let w: Vec<u8> = made()\n"
                                 "            view_n(v, 1)\n"
                                 "        }\n"
                                 "        .none => {}\n"
                                 "    }\n"
                                 "}\n",
                                 true),
              Conflicts{"NX0201 let w: Vec<u8> = made()"});
}

// ----- Lent bindings (ADR 0056) -----

// As a plain `match` and a `match edit` lower them. The graph tests write them by hand, and
// AMatchEditLowersToBindingsThatAreLentToEdit holds the two equal.

constexpr std::string_view kLent{"fn made() -> Vec<u8> => made()\n"
                                 "fn size(o: Option<Vec<u8>>) -> usize => 0\n"
                                 "fn drain(edit o: Option<Vec<u8>>) -> usize => 0\n"
                                 "fn eat(take o: Option<Vec<u8>>) -> usize => 0\n"
                                 "fn drain_pair(edit o: Option<Pair>) -> usize => 0\n"
                                 "fn drain_rows(edit o: Option<Vec<Pair>>) -> usize => 0\n"
                                 "fn glance(o: Option<Vec<u8>>) -> View<u8> from o => glance(o)\n"
                                 "fn mixed(a: Vec<u8>, o: Option<Vec<u8>>) { }\n"
                                 "fn set_n(edit a: Vec<u8>, n: usize) { }\n"
                                 "fn two_n(n: usize, m: usize) { }\n"
                                 "fn boxed() -> Option<Vec<u8>> => boxed()\n"
                                 "fn drain_all(edit o: Option<Vec<Vec<u8>>>) -> usize => 0\n"
                                 "struct Slot { held: Option<Vec<u8>> }\n"
                                 "fn slotted() -> Slot => slotted()\n"
                                 "fn slot_of(edit w: ViewMut<Option<Vec<u8>>>) -> View<u8> from w"
                                 " => slot_of(edit w)\n"
                                 "enum Job {\n    both(Vec<u8>, Vec<u8>),\n"
                                 "    mixed(Vec<u8>, usize, Vec<u8>),\n    one(Vec<u8>),\n"
                                 "    idle,\n}\n"
                                 "fn glance_job(j: Job) -> View<u8> from j => glance_job(j)\n"};

// What the loans of f say, whose pattern bindings of those names are lent: each report, explained,
// as said_of gives it with its code first.
[[nodiscard]] Saids said_of_lent(std::string_view program, nex::AccessMode mode,
                                 const std::vector<std::string_view>& bindings = {"a"}) {
    const std::string text = std::format("{}{}{}", kHelpers, kLent, program);
    const flow_fixture::Lowered made = flow_fixture::lowered({{.path = "main", .text = text}});
    const nex::analysis::flow::Graph graph = flow_fixture::lent(made, "f", bindings, mode);
    const ownership::detail::GraphFacts facts = ownership::detail::facts_of(graph);
    ownership::detail::Loans loans{graph,
                                   made.typed.analysis,
                                   made.typed.checked.resolution,
                                   facts,
                                   ownership::detail::Classify::no,
                                   {.with_drop_block = {}}};
    const auto text_of = [&text](nex::Span span) {
        return text.substr(span.begin, span.end - span.begin);
    };
    Saids said;
    for (ownership::detail::Violation& violation : loans.conflicts()) {
        loans.explain(violation);
        said.push_back({.at = text_of(violation.at),
                        .message = std::format("{} {}", violation.code.text(), violation.message)});
        for (const nex::RelatedLocation& related : violation.related) {
            said.push_back({.at = text_of(related.span), .message = related.message});
        }
    }
    return said;
}

// The codes and places alone.
[[nodiscard]] std::vector<std::string>
codes_of_lent(std::string_view program, nex::AccessMode mode,
              const std::vector<std::string_view>& bindings = {"a"}) {
    std::vector<std::string> found;
    for (const Said& said : said_of_lent(program, mode, bindings)) {
        if (said.message.starts_with("NX")) {
            found.push_back(std::format("{} {}", said.message.substr(0, 6), said.at));
        }
    }
    return found;
}

// The same, of an f that matches x and does that with its payload a.
[[nodiscard]] std::vector<std::string>
conflicts_of_lent(std::string_view parameters, std::string_view arm, nex::AccessMode mode) {
    return codes_of_lent(std::format("fn f({}) {{\n    match x {{\n        .some(a) => {{\n{}\n"
                                     "        }}\n        .none => {{}}\n    }}\n}}\n",
                                     parameters, arm),
                         mode);
}

constexpr std::string_view kEditSlot{"edit x: Option<Vec<u8>>"};

// Row 12: up to the last use of the binding, and not to the end of the arm.
TEST(OwnershipLoans, AScrutineeIsLentUpToTheLastUseOfALentBinding) {
    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        expect_same(conflicts_of_lent(kEditSlot, "x = .none\n_ = peek_len(a)", mode),
                    Conflicts{"NX0201 x = .none"});
        expect_same(conflicts_of_lent(kEditSlot, "_ = peek_len(a)\nx = .none", mode), Conflicts{});
        expect_same(conflicts_of_lent(kEditSlot, "_ = drain(edit x)\n_ = a.len", mode),
                    Conflicts{"NX0201 x"});
        expect_same(
            conflicts_of_lent("take x: Option<Vec<u8>>", "_ = eat(take x)\n_ = a.len", mode),
            Conflicts{"NX0201 x"});
        expect_same(
            conflicts_of_lent("take x: Option<Vec<u8>>", "_ = a.len\n_ = eat(take x)", mode),
            Conflicts{});
        // A use on one way is a use, and one on a later pass of a loop is too.
        expect_same(conflicts_of_lent("edit x: Option<Vec<u8>>, c: bool",
                                      "x = .none\nif c { _ = peek_len(a) }", mode),
                    Conflicts{"NX0201 x = .none"});
        expect_same(conflicts_of_lent("edit x: Option<Vec<u8>>, n: usize",
                                      "for _ in 0..n {\n_ = peek_len(a)\nx = .none\n}", mode),
                    Conflicts{"NX0201 x = .none"});
    }
}

// Row 13: a named view, which the message names, and under `match edit` an exclusive one.
TEST(OwnershipLoans, ALentBindingIsANamedViewOfTheScrutinee) {
    const auto program = [](std::string_view access) {
        return std::format("fn f(edit x: Option<Vec<u8>>) {{\n    match x {{\n"
                           "        .some(a) => {{\n            {}\n            _ = peek_len(a)\n"
                           "        }}\n        .none => {{}}\n    }}\n}}\n",
                           access);
    };
    const Saids edited{
        {.at = "x = .none", .message = "NX0201 `x` is edited while `a` holds a view of it"},
        {.at = "a", .message = "the view starts here"},
        {.at = "a", .message = "`a` is last used here"}};
    EXPECT_EQ(said_of_lent(program("x = .none"), nex::AccessMode::read), edited);
    EXPECT_EQ(said_of_lent(program("x = .none"), nex::AccessMode::edit), edited);
    EXPECT_EQ(said_of_lent(program("_ = size(x)"), nex::AccessMode::read), Saids{});
    EXPECT_EQ(
        said_of_lent(program("_ = size(x)"), nex::AccessMode::edit),
        (Saids{{.at = "x", .message = "NX0209 `x` is read while `a` holds an exclusive view of it"},
               {.at = "a", .message = "the view starts here"},
               {.at = "a", .message = "`a` is last used here"}}));
}

// What a statement borrows of the binding holds the scrutinee too, until the call that takes it.
TEST(OwnershipLoans, WhatIsBorrowedOfALentBindingKeepsTheScrutineeLent) {
    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        expect_same(conflicts_of_lent(kEditSlot, "read_n(a, drain(edit x))", mode),
                    Conflicts{"NX0201 x"});
        // Through a part of it, and through a part of a part.
        expect_same(
            conflicts_of_lent("edit x: Option<Pair>", "read_n(a.first, drain_pair(edit x))", mode),
            Conflicts{"NX0201 x"});
        expect_same(conflicts_of_lent("edit x: Option<Vec<Pair>>",
                                      "read_n(a[0].first, drain_rows(edit x))", mode),
                    Conflicts{"NX0201 x"});
        // What is copied out of it holds nothing.
        expect_same(conflicts_of_lent(kEditSlot, "two_n(a.len, drain(edit x))", mode), Conflicts{});
    }
    expect_same(conflicts_of_lent(kEditSlot, "mixed(a, x)", nex::AccessMode::read), Conflicts{});
    expect_same(conflicts_of_lent(kEditSlot, "set_n(edit a, size(x))", nex::AccessMode::edit),
                Conflicts{"NX0209 x"});
}

// A binding that is lent to edit edits the scrutinee where the match reads it, and what is done
// through the binding is then no access of the scrutinee.
TEST(OwnershipLoans, ABindingLentToEditEditsTheScrutineeWhereItIsFormed) {
    constexpr std::string_view kViewed{"fn f(edit x: Option<Vec<u8>>) {\n    let v = glance(x)\n"
                                       "    match x {\n        .some(a) => a.clear()\n"
                                       "        .none => {}\n    }\n    _ = v.len\n}\n"};
    EXPECT_EQ(said_of_lent(kViewed, nex::AccessMode::edit),
              (Saids{{.at = "x", .message = "NX0201 `x` is edited while `v` holds a view of it"},
                     {.at = "glance(x)", .message = "the view starts here"},
                     {.at = "v.len", .message = "`v` is last used here"}}));
    EXPECT_EQ(said_of_lent(kViewed, nex::AccessMode::read), Saids{});
    EXPECT_EQ(conflicts_of_lent(kEditSlot, "a.clear()\na[0] = 1\na = made()\na.clear()\nx = .none",
                                nex::AccessMode::edit),
              Conflicts{});
}

// A store to the binding writes through its reference, so it uses it and gives it no new one.
TEST(OwnershipLoans, AStoreToALentBindingIsAUseOfIt) {
    EXPECT_EQ(conflicts_of_lent(kEditSlot, "x = .none\na = made()", nex::AccessMode::edit),
              Conflicts{"NX0201 x = .none"});
    EXPECT_EQ(conflicts_of_lent("edit x: Option<Pair>", "x = .none\na.first = made()",
                                nex::AccessMode::edit),
              Conflicts{"NX0201 x = .none"});
    EXPECT_EQ(
        conflicts_of_lent(kEditSlot, "a = made()\nx = .none\n_ = a.len", nex::AccessMode::edit),
        Conflicts{"NX0201 x = .none"});
}

// It holds what the payload views as well as the scrutinee.
TEST(OwnershipLoans, ALentBindingKeepsWhatItsPayloadViewsLent) {
    const auto program = [](std::string_view access) {
        return std::format("fn f(edit b: Vec<u8>) {{\n    var x = maybe_mut(edit b)\n"
                           "    match x {{\n        .some(a) => {{\n            {}\n"
                           "            _ = a[0]\n        }}\n        .none => {{}}\n    }}\n}}\n",
                           access);
    };
    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        for (const auto& [access, message] :
             {std::pair{"b.clear()", "NX0201 `b` is edited while `a` holds a view of it"},
              std::pair{"_ = peek_len(b)",
                        "NX0209 `b` is read while `a` holds an exclusive view of it"},
              std::pair{"x = .none", "NX0201 `x` is edited while `a` holds a view of it"}}) {
            const Saids said = said_of_lent(program(access), mode);
            ASSERT_FALSE(said.empty()) << access;
            EXPECT_EQ(said.front().message, message);
        }
    }
}

// Only the rule that the whole scrutinee is lent refuses a change of another field.
TEST(OwnershipLoans, AChangeBesideALentPayloadIsConservative) {
    for (const auto& [changed, conservative] :
         {std::pair{"n = 1", true}, std::pair{"slot = .none", false}}) {
        const flow_fixture::Lowered made = flow_fixture::lowered(
            {{.path = "main",
              .text =
                  std::format("{}struct Cell {{ slot: Option<Vec<u8>>, n: usize }}\n"
                              "fn f(edit c: Cell) {{\n    match c.slot {{\n"
                              "        .some(a) => {{\n            c.{}\n            _ = a.len\n"
                              "        }}\n        .none => {{}}\n    }}\n}}\n",
                              kHelpers, changed)}});
        const nex::analysis::flow::Graph graph =
            flow_fixture::lent(made, "f", {"a"}, nex::AccessMode::read);
        const ownership::detail::GraphFacts facts = ownership::detail::facts_of(graph);
        ownership::detail::Loans loans{graph,
                                       made.typed.analysis,
                                       made.typed.checked.resolution,
                                       facts,
                                       ownership::detail::Classify::yes,
                                       {.with_drop_block = {}}};
        const std::vector<ownership::detail::Violation> found = loans.conflicts();
        ASSERT_EQ(found.size(), 1U) << changed;
        EXPECT_EQ(found.front().code.text(), "NX0201");
        EXPECT_EQ(found.front().conservative, conservative) << changed;
    }
}

// Row 14: a view that is made from the binding is one of the scrutinee too.
TEST(OwnershipLoans, AViewOfALentBindingKeepsTheScrutineeLent) {
    constexpr std::string_view kAll{"edit x: Option<Vec<Vec<u8>>>"};

    struct Made {
        std::string_view parameters;
        std::string_view view;
    };

    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        for (const auto& [parameters, view] : std::vector<Made>{
                 {.parameters = kEditSlot, .view = "let v: View<u8> = a"},
                 {.parameters = kEditSlot, .view = "let v: View<u8> = a[1..]"},
                 {.parameters = kEditSlot, .view = "let v: View<u8> = a[1..][1..]"},
                 {.parameters = kEditSlot, .view = "let v = head(a)"},
                 {.parameters = kEditSlot, .view = "let v = head(a[1..])"},
                 {.parameters = kEditSlot, .view = "let v = whole(a)"},
                 {.parameters = kEditSlot, .view = "let v = head(whole(a))"},
                 {.parameters = "edit x: Option<Pair>", .view = "let v: View<u8> = a.first"},
                 {.parameters = kAll, .view = "let v: View<u8> = a[0]"},
                 {.parameters = kAll, .view = "let v: View<u8> = a[0..][0]"},
                 {.parameters = kAll, .view = "let v = whole(a[0..][0])"},
             }) {
            expect_same(
                conflicts_of_lent(parameters, std::format("{}\nx = .none\n_ = v.len", view), mode),
                Conflicts{"NX0201 x = .none"}, view);
            expect_same(
                conflicts_of_lent(parameters, std::format("{}\n_ = v.len\nx = .none", view), mode),
                Conflicts{}, view);
        }
    }
    for (const std::string_view view :
         {"let m: ViewMut<u8> = a", "let m: ViewMut<u8> = a[1..]", "let m = whole_mut(edit a)"}) {
        expect_same(conflicts_of_lent(kEditSlot, std::format("{}\n_ = size(x)\nm[0] = 1", view),
                                      nex::AccessMode::edit),
                    Conflicts{"NX0209 x"}, view);
        expect_same(conflicts_of_lent(kEditSlot, std::format("{}\nm[0] = 1\n_ = size(x)", view),
                                      nex::AccessMode::edit),
                    Conflicts{}, view);
    }
}

// Without a name too, until the call that takes it.
TEST(OwnershipLoans, AViewArgumentOfALentBindingKeepsTheScrutineeLent) {
    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        for (const std::string_view view : {"a", "a[1..]", "head(a)", "whole(a)"}) {
            expect_same(
                conflicts_of_lent(kEditSlot, std::format("view_n({}, drain(edit x))", view), mode),
                Conflicts{"NX0201 x"}, view);
            expect_same(
                conflicts_of_lent(kEditSlot, std::format("n_view(drain(edit x), {})", view), mode),
                Conflicts{"NX0201 x"}, view);
            expect_same(
                conflicts_of_lent(kEditSlot, std::format("view_n({}, 1)\nx = .none", view), mode),
                Conflicts{}, view);
        }
        expect_same(conflicts_of_lent("edit x: Option<Vec<Vec<u8>>>",
                                      "read_n(a[0..][0], drain_all(edit x))", mode),
                    Conflicts{"NX0201 x"});
        expect_same(conflicts_of_lent("edit x: Option<Vec<Vec<u8>>>",
                                      "two_n(a[0..][0].len, drain_all(edit x))", mode),
                    Conflicts{});
        expect_same(conflicts_of_lent(kEditSlot, "_ = a[drain(edit x)]", mode),
                    Conflicts{"NX0201 x"});
    }
}

// The report names the view and not the binding that it is made from.
TEST(OwnershipLoans, AViewOfALentBindingIsNamed) {
    EXPECT_EQ(
        said_of_lent("fn f(edit x: Option<Vec<u8>>) {\n    match x {\n"
                     "        .some(a) => {\n            let v: View<u8> = a\n"
                     "            x = .none\n            _ = v.len\n        }\n"
                     "        .none => {}\n    }\n}\n",
                     nex::AccessMode::read),
        (Saids{{.at = "x = .none", .message = "NX0201 `x` is edited while `v` holds a view of it"},
               {.at = "a", .message = "the view starts here"},
               {.at = "v.len", .message = "`v` is last used here"}}));
}

// A change through the binding is one of what its views are of.
TEST(OwnershipLoans, AChangeThroughALentBindingIsRefusedUnderAViewOfIt) {
    for (const std::string_view view :
         {"let v: View<u8> = a", "let v: View<u8> = a[1..]", "let v = whole(a)"}) {
        for (const auto& [change, at] :
             {std::pair{"a.clear()", "NX0201 a.clear"}, std::pair{"a[0] = 1", "NX0201 a[0] = 1"},
              std::pair{"a = made()", "NX0201 a = made()"}}) {
            EXPECT_EQ(conflicts_of_lent(kEditSlot, std::format("{}\n{}\n_ = v.len", view, change),
                                        nex::AccessMode::edit),
                      Conflicts{at})
                << view;
            EXPECT_EQ(conflicts_of_lent(kEditSlot, std::format("{}\n_ = v.len\n{}", view, change),
                                        nex::AccessMode::edit),
                      Conflicts{})
                << view;
        }
    }
}

// Row 14: its origin is that of the scrutinee, so it goes where a view of that may go.
TEST(OwnershipLoans, AViewOfALentBindingHasTheOriginOfTheScrutinee) {
    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        for (const std::string_view view : {"a", "a[1..]", "head(a)", "whole(a)"}) {
            const auto returned = [view, mode](std::string_view head, std::string_view start) {
                return codes_of_lent(
                    std::format("fn f({} {{\n{}    match x {{\n"
                                "        .some(a) => {{ return {} }}\n"
                                "        .none => {{}}\n    }}\n    return []\n}}\n",
                                head, start, view),
                    mode);
            };
            const std::string refused = std::format("return {}", view);
            expect_same(returned("edit x: Option<Vec<u8>>) -> View<u8> from x", ""), Conflicts{},
                        view);
            expect_same(returned("edit x: Option<Vec<u8>>, o: Vec<u8>) -> View<u8> from o", ""),
                        Conflicts{"NX0205 " + refused}, view);
            expect_same(returned("take x: Option<Vec<u8>>, o: Vec<u8>) -> View<u8> from o", ""),
                        Conflicts{"NX0202 " + refused}, view);
            expect_same(returned("o: Vec<u8>) -> View<u8> from o", "var x = boxed()\n"),
                        Conflicts{"NX0202 " + refused}, view);
        }
    }
}

// The binding ends with its arm, and what it refers to does not.
TEST(OwnershipLoans, AViewOfALentBindingOutlivesTheArmAndNotTheOwner) {
    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        for (const std::string_view view : {"a", "a[1..]", "head(a)", "whole(a)"}) {
            const std::string match =
                std::format("match x {{ .some(a) => {}, .none => [] }}", view);
            expect_same(codes_of_lent(std::format("fn f(edit x: Option<Vec<u8>>) {{\n"
                                                  "    let r: View<u8> = {}\n    _ = r.len\n"
                                                  "    x = .none\n}}\n",
                                                  match),
                                      mode),
                        Conflicts{}, view);
            expect_same(codes_of_lent(std::format("fn f(edit x: Option<Vec<u8>>) {{\n"
                                                  "    let r: View<u8> = {}\n    x = .none\n"
                                                  "    _ = r.len\n}}\n",
                                                  match),
                                      mode),
                        Conflicts{"NX0201 x = .none"}, view);
            expect_same(codes_of_lent(std::format("fn f() {{\n    var r: View<u8> = []\n"
                                                  "    if true {{\n        var x = boxed()\n"
                                                  "        let s: View<u8> = {}\n        r = s\n"
                                                  "    }}\n    _ = r.len\n}}\n",
                                                  match),
                                      mode),
                        Conflicts{"NX0202 r.len"}, view);
        }
    }
}

// A view that is stored through a ViewMut is held until the function is left.
TEST(OwnershipLoans, AStoredViewOfALentBindingKeepsBothLent) {
    constexpr std::string_view kStore{"edit x: Option<Vec<u8>>, edit w: ViewMut<View<u8>>"};
    for (const std::string_view stored :
         {"w[0] = a[..]", "store(edit w, a)", "store_all(edit w, a)"}) {
        for (const auto& [change, at] : {std::pair{"x = .none", "NX0201 x = .none"},
                                         std::pair{"a = made()", "NX0201 a = made()"}}) {
            expect_same(conflicts_of_lent(kStore, std::format("{}\n{}", stored, change),
                                          nex::AccessMode::edit),
                        Conflicts{at}, stored);
            expect_same(conflicts_of_lent(kStore, std::format("{}\n{}", change, stored),
                                          nex::AccessMode::edit),
                        change == std::string_view{"x = .none"} ? Conflicts{at} : Conflicts{},
                        stored);
        }
        expect_same(conflicts_of_lent("take x: Option<Vec<u8>>, edit w: ViewMut<View<u8>>", stored,
                                      nex::AccessMode::read),
                    Conflicts{std::format("NX0202 {}", stored)}, stored);
        expect_same(conflicts_of_lent("x: Option<Vec<u8>>, edit w: ViewMut<View<u8>>", stored,
                                      nex::AccessMode::read),
                    Conflicts{}, stored);
    }
}

// What is matched may be a part of a temporary, which ends with its statement.
TEST(OwnershipLoans, AViewOfALentBindingDoesNotOutliveAMatchedTemporary) {
    const auto program = [](std::string_view view) {
        return std::format("fn f() {{\n    let r: View<u8> = match slotted().held {{\n"
                           "        .some(a) => {},\n        .none => [],\n    }}\n"
                           "    _ = r.len\n}}\n",
                           view);
    };
    for (const std::string_view view : {"a[1..]", "head(a)", "whole(a)"}) {
        const std::vector<std::string> found = codes_of_lent(program(view), nex::AccessMode::read);
        ASSERT_EQ(found.size(), 1U) << view;
        EXPECT_TRUE(found.front().starts_with("NX0202 let r")) << found.front();
    }
    EXPECT_EQ(codes_of_lent("fn f() {\n    let n = match slotted().held {\n"
                            "        .some(a) => head(a).len,\n        .none => 0,\n    }\n"
                            "    _ = n\n}\n",
                            nex::AccessMode::read),
              Conflicts{});
}

// Row 16a: the bindings of one pattern are separate parts of the scrutinee.
TEST(OwnershipLoans, TheLentBindingsOfOnePatternDoNotConflict) {
    const auto found = [](std::string_view pattern, std::string_view arm) {
        return codes_of_lent(std::format("fn f(edit x: Job) {{\n    match x {{\n"
                                         "        {} => {{\n{}\n        }}\n        _ => {{}}\n"
                                         "    }}\n}}\n",
                                         pattern, arm),
                             nex::AccessMode::edit, {"a", "b"});
    };
    // One that is lent beside what is copied of the scrutinee after it.
    expect_same(codes_of_lent("fn f(edit x: Job) {\n    match x {\n"
                              "        .mixed(a, n, _) => resize(edit a, n),\n"
                              "        _ => {}\n    }\n}\n",
                              nex::AccessMode::edit),
                Conflicts{});
    for (const std::string_view pattern : {".both(a, b)", ".mixed(a, _, b)", ".mixed(a, n, b)"}) {
        expect_same(found(pattern, "b.clear()\na.clear()\nb.clear()"), Conflicts{}, pattern);
        expect_same(found(pattern, "exchange(edit a, edit b)"), Conflicts{}, pattern);
        expect_same(found(pattern, "let v: View<u8> = a\nb.clear()\n_ = v.len"), Conflicts{},
                    pattern);
        expect_same(found(pattern, "let v: View<u8> = b\na = made()\n_ = v.len"), Conflicts{},
                    pattern);
        // Each conflicts with the scrutinee, and a view of it with a change through it.
        expect_same(found(pattern, "x = .idle\na.clear()"), Conflicts{"NX0201 x = .idle"}, pattern);
        expect_same(found(pattern, "x = .idle\nb.clear()"), Conflicts{"NX0201 x = .idle"}, pattern);
        expect_same(found(pattern, "let v: View<u8> = b\nb.clear()\n_ = v.len"),
                    Conflicts{"NX0201 b.clear"}, pattern);
        expect_same(found(pattern, "let v: View<u8> = b\nx = .idle\n_ = v.len"),
                    Conflicts{"NX0201 x = .idle"}, pattern);
    }
}

// They conflict with what was there before the match, in each arm, and with those of another
// pattern, which may name the same part.
TEST(OwnershipLoans, TheLentBindingsOfEachPatternEditTheScrutinee) {
    const auto viewed = [](std::string_view both, std::string_view one) {
        return codes_of_lent(std::format("fn f(edit x: Job) {{\n    let v = glance_job(x)\n"
                                         "    match x {{\n        .both(a, b) => {{ {} }}\n"
                                         "        .one(c) => {{ {} }}\n        _ => {{}}\n"
                                         "    }}\n}}\n",
                                         both, one),
                             nex::AccessMode::edit, {"a", "b", "c"});
    };
    EXPECT_EQ(viewed("_ = v.len", ""), Conflicts{"NX0201 x"});
    EXPECT_EQ(viewed("", "_ = v.len"), Conflicts{"NX0201 x"});
    EXPECT_EQ(viewed("exchange(edit a, edit b)", "c.clear()"), Conflicts{});
    // An argument that waits for the match is there before it too.
    EXPECT_EQ(codes_of_lent("fn job_n(j: Job, n: usize) { }\nfn f(edit x: Job) {\n"
                            "    job_n(x, match x { .both(a, b) => a.len + b.len, _ => 0 })\n}\n",
                            nex::AccessMode::edit, {"a", "b"}),
              Conflicts{"NX0204 match x { .both(a, b) => a.len + b.len, _ => 0 }"});
    const auto nested = [](std::string_view arm) {
        return codes_of_lent(std::format("fn f(edit x: Job) {{\n    match x {{\n"
                                         "        .both(a, _) => {{\n            match x {{\n"
                                         "                .both(_, b) => {{ {} }}\n"
                                         "                _ => {{}}\n            }}\n"
                                         "        }}\n        _ => {{}}\n    }}\n}}\n",
                                         arm),
                             nex::AccessMode::edit, {"a", "b"});
    };
    EXPECT_EQ(nested("b.clear()\na.clear()"), Conflicts{"NX0201 x"});
    EXPECT_EQ(nested("b.clear()"), Conflicts{});
}

// Row 16b: a binding holds the name that the scrutinee is reached by, and all that this one views.
TEST(OwnershipLoans, AScrutineeBehindAViewMutIsLentWithItsOwner) {
    constexpr std::string_view kOwned{"edit p: Vec<Option<Vec<u8>>>"};
    constexpr std::string_view kGiven{"edit w: ViewMut<Option<Vec<u8>>>"};
    constexpr std::string_view kFormed{"let w: ViewMut<Option<Vec<u8>>> = p\n"};
    const auto found = [](std::string_view parameters, std::string_view start, std::string_view arm,
                          std::string_view end, nex::AccessMode mode) {
        return codes_of_lent(std::format("fn f({}) {{\n{}match w[0] {{\n.some(a) => {{\n{}\n}}\n"
                                         ".none => {{}}\n}}\n{}\n}}\n",
                                         parameters, start, arm, end),
                             mode);
    };
    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        expect_same(found(kOwned, kFormed, "p.clear()\n_ = a.len", "", mode),
                    Conflicts{"NX0201 p.clear"});
        expect_same(found(kOwned, kFormed, "let v: View<u8> = a\np.clear()\n_ = v.len", "", mode),
                    Conflicts{"NX0201 p.clear"});
        expect_same(found(kOwned, kFormed, "_ = a.len\np.clear()", "", mode), Conflicts{});
        for (const auto& [parameters, start] :
             {std::pair{kOwned, kFormed}, std::pair{kGiven, std::string_view{}}}) {
            expect_same(found(parameters, start, "w[0] = .none\n_ = a.len", "", mode),
                        Conflicts{"NX0201 w[0] = .none"});
            expect_same(found(parameters, start, "_ = a.len\nw[0] = .none", "", mode), Conflicts{});
        }
    }
    // A view that is older than the match.
    for (const auto& [parameters, start] :
         {std::pair{kOwned, kFormed}, std::pair{kGiven, std::string_view{}}}) {
        const std::string before = std::format("{}let v = slot_of(edit w)\n", start);
        expect_same(found(parameters, before, "a.clear()", "_ = v.len", nex::AccessMode::edit),
                    Conflicts{"NX0201 w"});
        expect_same(found(parameters, before, "_ = v.len\na.clear()", "", nex::AccessMode::edit),
                    Conflicts{"NX0201 w"});
        expect_same(found(parameters, before, "a.clear()", "", nex::AccessMode::edit), Conflicts{});
        expect_same(found(parameters, before, "_ = a.len", "_ = v.len", nex::AccessMode::read),
                    Conflicts{});
    }
}

// Through a View the origin is that of the View, and no local owner is left behind.
TEST(OwnershipLoans, AViewOfAPayloadBehindAViewHasTheOriginOfThat) {
    const auto found = [](std::string_view head, std::string_view start) {
        return codes_of_lent(std::format("fn f({} {{\n{}    match w[0] {{\n"
                                         "        .some(a) => {{ return a[1..] }}\n"
                                         "        .none => {{}}\n    }}\n    return []\n}}\n",
                                         head, start),
                             nex::AccessMode::read);
    };
    EXPECT_EQ(found("w: View<Option<Vec<u8>>>) -> View<u8> from w", ""), Conflicts{});
    EXPECT_EQ(found("edit w: ViewMut<Option<Vec<u8>>>) -> View<u8> from w", ""), Conflicts{});
    EXPECT_EQ(found("w: View<Option<Vec<u8>>>, o: Vec<u8>) -> View<u8> from o", ""),
              Conflicts{"NX0205 return a[1..]"});
    EXPECT_EQ(found("take p: Vec<Option<Vec<u8>>>, o: Vec<u8>) -> View<u8> from o",
                    "let w: ViewMut<Option<Vec<u8>>> = p\n"),
              Conflicts{"NX0202 return a[1..]"});
}

// Row 16b for a lent binding that is matched itself.
TEST(OwnershipLoans, ANestedMatchLendsTheOuterBindingAndTheScrutinee) {
    const auto found = [](std::string_view head, std::string_view arm, nex::AccessMode mode) {
        return codes_of_lent(std::format("fn f({} {{\n    match x {{\n        .some(a) => {{\n"
                                         "            match a {{\n"
                                         "                .some(b) => {{\n{}\n}}\n"
                                         "                .none => {{}}\n            }}\n"
                                         "        }}\n        .none => {{}}\n    }}\n{}}}\n",
                                         head, arm, head.contains("->") ? "return []\n" : ""),
                             mode, {"a", "b"});
    };
    constexpr std::string_view kDeep{"edit x: Option<Option<Vec<u8>>>)"};
    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        for (const std::string_view change : {"x = .none", "a = .none"}) {
            // A binding that is lent to be read is not assigned, which another rule refuses.
            for (const std::string_view use : {"_ = b.len", "let v: View<u8> = b\n_ = v.len"}) {
                expect_same(found(kDeep, std::format("{}\n{}", change, use), mode),
                            Conflicts{std::format("NX0201 {}", change)}, use);
                expect_same(found(kDeep, std::format("{}\n{}", use, change), mode), Conflicts{},
                            use);
            }
        }
        expect_same(found(kDeep, "let v: View<u8> = b\nx = .none\n_ = v.len", mode),
                    Conflicts{"NX0201 x = .none"});
        expect_same(
            found("edit x: Option<Option<Vec<u8>>>) -> View<u8> from x", "return b[1..]", mode),
            Conflicts{});
        expect_same(found("take x: Option<Option<Vec<u8>>>, o: Vec<u8>) -> View<u8> from o",
                          "return b[1..]", mode),
                    Conflicts{"NX0202 return b[1..]"});
    }
    // Under `match edit` the outer binding is not used while the inner one is live.
    expect_same(found(kDeep, "_ = size(a)\nb.clear()", nex::AccessMode::edit),
                Conflicts{"NX0209 a"});
    expect_same(found(kDeep, "b.clear()\n_ = size(a)", nex::AccessMode::edit), Conflicts{});
    expect_same(found(kDeep, "_ = size(a)\n_ = b.len", nex::AccessMode::read), Conflicts{});
}

// What a payload that is a ViewMut views is in another owner than what is matched, and a view of it
// may outlive the one and not the other.
TEST(OwnershipLoans, AViewThroughALentViewMutOutlivesWhatIsMatched) {
    const auto found = [](std::string_view head, std::string_view start, std::string_view pattern,
                          std::string_view arm) {
        return codes_of_lent(std::format("struct Bad {{ text: Vec<u8> }}\n"
                                         "fn split(edit b: Vec<u8>) -> ViewMut<u8> throws(Bad)"
                                         " {{ return b }}\n"
                                         "fn seen(edit w: ViewMut<u8>) -> View<u8> from w => []\n"
                                         "fn f({}) -> View<u8> from b {{\n{}match x {{\n"
                                         "{} => {{\n{}\n}}\n_ => {{}}\n}}\nreturn []\n}}\n",
                                         head, start, pattern, arm),
                             nex::AccessMode::edit);
    };
    constexpr std::string_view kSome{"var x = maybe_mut(edit b)\n"};
    constexpr std::string_view kTried{"var x = split(edit b)\n"};
    for (const std::string_view view :
         {"seen(edit a)", "seen(edit a[1..])", "seen(edit cells(edit a))"}) {
        const std::string returned = std::format("return {}", view);
        expect_same(found("edit b: Vec<u8>", kSome, ".some(a)", returned), Conflicts{}, view);
        expect_same(found("edit b: Vec<u8>", kTried, ".ok(a)", returned), Conflicts{}, view);
        expect_same(found("b: Vec<u8>", "var p = made()\nvar x = maybe_mut(edit p)\n", ".some(a)",
                          returned),
                    Conflicts{"NX0202 " + returned}, view);
    }
    // The error is a part of what is matched itself.
    expect_same(found("edit b: Vec<u8>", kTried, ".err(a)", "return a.text[1..]"),
                Conflicts{"NX0202 return a.text[1..]"});
    // It is lent to the view all the same.
    expect_same(
        found("edit b: Vec<u8>", kSome, ".some(a)", "let v = seen(edit a)\nx = .none\n_ = v.len"),
        Conflicts{"NX0201 x = .none"});
    expect_same(
        found("edit b: Vec<u8>", kSome, ".some(a)", "let v = seen(edit a)\nb.clear()\n_ = v.len"),
        Conflicts{"NX0201 b.clear"});
    expect_same(
        found("edit b: Vec<u8>", kSome, ".some(a)", "let v = seen(edit a)\n_ = v.len\nx = .none"),
        Conflicts{});
}

// The rest is found in a program as it is written, by every rule at once.

// Rows 12 to 14: what is done to x, or to the field of it that is matched, while a is used.
TEST(OwnershipLoans, AMatchLendsItsScrutineeToTheLastUseOfABinding) {
    const auto found = [](std::string_view parameters, std::string_view scrutinee,
                          std::string_view arm) {
        std::vector<std::string> codes;
        for (const Found& one :
             found_in(std::format("struct Cell {{ slot: Option<Vec<u8>>, n: usize }}\n"
                                  "fn made() -> Vec<u8> => made()\n"
                                  "fn eat(take o: Option<Vec<u8>>) {{ }}\n"
                                  "fn swap(edit o: Option<Vec<u8>>) {{ }}\n"
                                  "fn f({}) {{\n    match {} {{\n        .some(a) => {{\n{}\n"
                                  "        }}\n        .none => {{}}\n    }}\n}}\n",
                                  parameters, scrutinee, arm))) {
            codes.push_back(std::format("{} {}", one.code, one.at));
        }
        return codes;
    };
    constexpr std::string_view kView{"let v: View<u8> = a"};
    constexpr std::string_view kTaken{"take x: Option<Vec<u8>>"};

    struct Changed {
        std::string_view parameters;
        std::string_view scrutinee;
        std::string_view change;
        std::string_view at;
    };

    for (const auto& [parameters, scrutinee, change, at] : {
             Changed{.parameters = "edit x: Option<Vec<u8>>",
                     .scrutinee = "x",
                     .change = "x = .none",
                     .at = "x = .none"},
             Changed{.parameters = "edit x: Option<Vec<u8>>",
                     .scrutinee = "x",
                     .change = "swap(edit x)",
                     .at = "x"},
             Changed{.parameters = "edit c: Cell",
                     .scrutinee = "c.slot",
                     .change = "c.slot = .none",
                     .at = "c.slot = .none"},
             Changed{.parameters = "edit w: Vec<Option<Vec<u8>>>",
                     .scrutinee = "w[0]",
                     .change = "w.clear()",
                     .at = "w.clear"},
             Changed{.parameters = "edit w: ViewMut<Option<Vec<u8>>>",
                     .scrutinee = "w[0]",
                     .change = "w[0] = .none",
                     .at = "w[0] = .none"},
             Changed{.parameters = kTaken, .scrutinee = "x", .change = "eat(take x)", .at = "x"},
             Changed{.parameters = "take c: Cell",
                     .scrutinee = "c.slot",
                     .change = "eat(take c.slot)",
                     .at = "c.slot"},
         }) {
        SCOPED_TRACE(change);
        const Conflicts refused{std::format("NX0201 {}", at)};
        expect_same(found(parameters, scrutinee, std::format("{}\nview_n(a, 1)", change)), refused);
        expect_same(
            found(parameters, scrutinee, std::format("{}\n{}\nview_n(v, 1)", kView, change)),
            refused);
        // A view of a view, and one that a call gives back.
        for (const std::string_view second : {"let u = v[1..]", "let u = head(v)"}) {
            expect_same(found(parameters, scrutinee,
                              std::format("{}\n{}\n{}\nview_n(u, 1)", kView, second, change)),
                        refused);
        }
        expect_same(found(parameters, scrutinee, std::format("view_n(a, 1)\n{}", change)),
                    Conflicts{});
        expect_same(
            found(parameters, scrutinee, std::format("{}\nview_n(v, 1)\n{}", kView, change)),
            Conflicts{});
    }
    expect_same(found("edit x: Option<Vec<u8>>", "x", "let n = a.len\nx = .none\n_ = n"),
                Conflicts{});
}

// Row 15: an arm that binds nothing, or only what is copied, lends nothing after its tests.
TEST(OwnershipLoans, AnArmWithNoLentBindingLendsNothing) {
    expect_clean({
        "fn made() -> Vec<u8> => made()\n"
        "fn f(edit x: Option<Vec<u8>>) {\n    match x {\n        .some(_) => { x = .none }\n"
        "        .none => { x = .some(made()) }\n    }\n}\n",
        "fn f(edit x: Option<Vec<u8>>) {\n    match x {\n"
        "        .some(a) => view_n(a, 1)\n        _ => { x = .none }\n    }\n}\n",
        "enum Job { sized(usize, Vec<u8>), idle }\n"
        "fn f(edit x: Job) -> usize {\n    match x {\n        .sized(n, _) => {\n"
        "            x = .idle\n            return n\n        }\n"
        "        .idle => { return 0 }\n    }\n}\n",
    });
}

// A whole temporary is the arm's own, and nothing else is lent.
TEST(OwnershipLoans, ABareNameOwnsAMatchedTemporary) {
    expect_clean({
        "fn boxed() -> Option<Vec<u8>> => boxed()\nfn eat(take o: Option<Vec<u8>>) { }\n"
        "fn f() {\n    match boxed() {\n        a => eat(take a)\n    }\n}\n",
    });
}

// A view that is kept for the next pass of a loop.
TEST(OwnershipLoans, AViewOfALentBindingIsKeptAcrossALoop) {
    const auto program = [](std::string_view after) {
        return std::format("fn f(edit x: Option<Vec<u8>>, n: usize) {{\n"
                           "    var v: View<u8> = []\n    for _ in 0..n {{\n"
                           "        view_n(v, 1)\n        match x {{\n"
                           "            .some(a) => {{ v = a[..] }}\n            .none => {{}}\n"
                           "        }}\n{}    }}\n}}\n",
                           after);
    };
    EXPECT_EQ(found_in(program("")), Founds{});
    EXPECT_EQ(found_in(program("        x = .none\n")),
              (Founds{{.line = 9, .at = "x = .none", .code = "NX0201"}}));
    EXPECT_EQ(found_in(program("        let e: View<u8> = []\n        v = e\n        x = .none\n")),
              Founds{});
}

// What a payload of a payload views is lent too, whichever of the two the pattern names.
TEST(OwnershipLoans, ANestedPayloadThatIsAViewMutKeepsWhatItViewsLent) {
    for (const std::string_view pattern : {".some(.some(a))", ".some(a)"}) {
        const auto program = [pattern](std::string_view arm) {
            return std::format("fn seen(o: Option<View<u8>>) {{ }}\n"
                               "fn f(edit b: Vec<u8>) {{\n"
                               "    let x: Option<Option<ViewMut<u8>>> = .some(maybe_mut(edit b))\n"
                               "    match x {{\n        {} => {{\n{}\n        }}\n"
                               "        _ => {{}}\n    }}\n}}\n",
                               pattern, arm);
        };
        const std::string_view use = pattern == ".some(a)"
                                         ? "match a { .some(c) => { _ = c[0] }, .none => {} }"
                                         : "_ = a[0]";
        EXPECT_EQ(found_in(program(std::format("b.clear()\n{}", use))),
                  (Founds{{.line = 6, .at = "b.clear", .code = "NX0201"}}))
            << pattern;
        EXPECT_EQ(found_in(program(std::format("_ = b.len\n{}", use))),
                  (Founds{{.line = 6, .at = "b.len", .code = "NX0209"}}))
            << pattern;
        EXPECT_EQ(found_in(program(std::format("{}\nb.clear()", use))), Founds{}) << pattern;
    }
}

// A plain match of what a pattern lends to edit: the inner binding holds both.
TEST(OwnershipLoans, AReadMatchUnderABindingLentToEditLendsBoth) {
    const auto found = [](std::string_view arm) {
        return codes_of_lent(
            std::format("fn f(edit x: Option<Option<Vec<u8>>>) {{\n    match x {{\n"
                        "        .some(a) => {{\n            match a {{\n"
                        "                .some(b) => {{\n{}\n}}\n"
                        "                .none => {{}}\n            }}\n"
                        "        }}\n        .none => {{}}\n    }}\n}}\n",
                        arm),
            nex::AccessMode::edit, {"a"});
    };
    EXPECT_EQ(found("a = .none\n_ = b.len"), Conflicts{"NX0201 a = .none"});
    EXPECT_EQ(found("x = .none\n_ = b.len"), Conflicts{"NX0201 x = .none"});
    EXPECT_EQ(found("let v: View<u8> = b\nx = .none\n_ = v.len"), Conflicts{"NX0201 x = .none"});
    EXPECT_EQ(found("_ = size(a)\n_ = b.len"), Conflicts{});
    EXPECT_EQ(found("_ = b.len\na = .none\nx = .none"), Conflicts{});
}

// The error of a Result may own storage beside a success that is a view. A pattern lends it, so a
// function may give back a view of that storage, or store one, and the caller keeps it lent.
TEST(OwnershipLoans, ACallLendsTheErrorThatIsBesideAView) {
    const auto codes = [](std::string_view head, std::string_view body) {
        std::vector<std::string> found;
        for (const Found& one : found_in(std::format(
                 "enum Fail {{ because(Vec<u8>), other }}\n"
                 "fn view_in(r: Result<View<u8>, Fail>) -> View<u8> from r => match r {{\n"
                 "    .ok(v) => v\n    .err(.because(e)) => e[..]\n    .err(_) => []\n}}\n"
                 "fn deep(o: Option<Result<View<u8>, Fail>>) -> View<u8> from o => match o {{\n"
                 "    .some(.err(.because(e))) => e[..]\n    _ => []\n}}\n"
                 "fn plain(r: Result<View<u8>, E>) -> View<u8> from r => match r {{\n"
                 "    .ok(v) => v\n    .err(_) => []\n}}\n"
                 "fn put_in(edit w: ViewMut<View<u8>>, r: Result<View<u8>, Fail>) {{\n"
                 "    match r {{\n        .err(.because(e)) => {{ w[0] = e[..] }}\n"
                 "        _ => {{}}\n    }}\n}}\n"
                 "fn part(b: Vec<u8>) -> View<u8> throws(Fail) {{ return b }}\n"
                 "fn f({} {{\n{}\n}}\n",
                 head, body))) {
            found.push_back(std::format("{} {}", one.code, one.at));
        }
        return found;
    };
    constexpr std::string_view kEnds{"match take r { .ok(_) => {}, .err(_) => {} }"};
    expect_same(codes("r: Result<View<u8>, Fail>) -> View<u8> from r", "return view_in(r)"),
                Conflicts{});
    expect_same(
        codes("b: Vec<u8>) -> View<u8> from b",
              "let r = part(b)\nmatch r { .ok(_) => {}, .err(_) => {} }\nreturn view_in(r)"),
        Conflicts{"NX0202 return view_in(r)"});
    expect_same(codes("b: Vec<u8>) -> View<u8> from b",
                      "let o: Option<Result<View<u8>, Fail>> = .some(part(b))\nreturn deep(o)"),
                Conflicts{"NX0202 return deep(o)"});
    expect_same(codes("b: Vec<u8>)",
                      std::format("let r = part(b)\nlet v = view_in(r)\n{}\nview_n(v, 1)", kEnds)),
                Conflicts{"NX0201 r"});
    expect_same(codes("b: Vec<u8>)",
                      std::format("let r = part(b)\nlet v = view_in(r)\nview_n(v, 1)\n{}", kEnds)),
                Conflicts{});
    expect_same(codes("b: Vec<u8>, edit w: ViewMut<View<u8>>)",
                      std::format("let r = part(b)\nput_in(edit w, r)\n{}", kEnds)),
                Conflicts{"NX0202 put_in(edit w, r)"});
    // An error that owns nothing leaves only what the success views.
    expect_same(codes("b: Vec<u8>) -> View<u8> from b",
                      "let r = payload(b)\nmatch r { .ok(_) => {}, .err(_) => {} }\n"
                      "return plain(r)"),
                Conflicts{});
}

// A call may not edit what it is lent a payload of, whichever of the two parameters comes first.
TEST(OwnershipLoans, ALentPayloadBesideAnEditOfItsScrutineeIsRejected) {
    constexpr std::string_view kBody{"fn f(edit v: Vec<Option<Vec<u8>>>) {\n"
                                     "    match v[0] { .some(b) => "};
    const auto program = [kBody](std::string_view parameters, std::string_view call) {
        return std::format("fn grow({}) {{ v.clear() }}\n{}{}, .none => {{}} }}\n}}\n", parameters,
                           kBody, call);
    };
    const std::string first =
        program("edit v: Vec<Option<Vec<u8>>>, b: Vec<u8>", "grow(edit v, b)");
    EXPECT_EQ(found_in(first), (Founds{{3, "v", "NX0201"}}));
    EXPECT_EQ(said_of(first), (Saids{{"v", "`v` is edited while `b` holds a view of it"},
                                     {"b", "the view starts here"},
                                     {"b", "`b` is last used here"}}));
    EXPECT_EQ(found_in(program("b: Vec<u8>, edit v: Vec<Option<Vec<u8>>>", "grow(b, edit v)")),
              (Founds{{3, "v", "NX0201"}}));
}

TEST(OwnershipLoans, TwoFieldMovesDoNotConflict) {
    EXPECT_EQ(
        conflicts_with_fields("fn f(take pair: Pair) { both(take pair.first, take pair.second) }\n"
                              "fn both(take a: Vec<u8>, take b: Vec<u8>) {}\n"),
        Conflicts{});
}

// `match take` moves its scrutinee in every arm and after the match (ADR 0056, row 10), and takes
// no value that the function does not own (rows 6 and 7).
TEST(OwnershipLoans, AMatchTakeMovesItsScrutinee) {
    expect_rejected({
        {.text = "enum Job { one(Vec<u8>), idle }\nfn f(take j: Job) {\n"
                 "    match take j { _ => {} }\n    match j { _ => {} }\n}\n",
         .found = {{.line = 4, .at = "j", .code = "NX0203"}}},
        {.text = "enum Job { one(Vec<u8>), idle }\nfn f(j: Job) {\n"
                 "    match take j { _ => {} }\n}\n",
         .found = {{.line = 3, .at = "j", .code = "NX0211"}}},
        {.text = "enum Job { one(Vec<u8>), idle }\nfn f(edit j: Job) {\n"
                 "    match take j { _ => {} }\n}\n",
         .found = {{.line = 3, .at = "j", .code = "NX0211"}}},
        {.text = "enum Job { one(Vec<u8>), idle }\nfn f(v: Vec<Job>) {\n"
                 "    match take v[0] { _ => {} }\n}\n",
         .found = {{.line = 3, .at = "v[0]", .code = "NX0211"}}},
        {.text = "enum Job { one(Vec<u8>), idle }\nstruct Slot { job: Job }\nfn f(p: Slot) {\n"
                 "    match take p.job { _ => {} }\n}\n",
         .found = {{.line = 4, .at = "p.job", .code = "NX0210"}}},
        {.text = "enum Job { one(Vec<u8>), idle }\nstruct Slot { job: Job }\n"
                 "fn f(take p: Slot) {\n    match take p.job { _ => {} }\n"
                 "    match p.job { _ => {} }\n}\n",
         .found = {{.line = 5, .at = "p.job", .code = "NX0203"}}},
    });
    // A Copy value is copied (row 8).
    EXPECT_EQ(found_in("fn f(take o: Option<u8>) {\n    match take o { _ => {} }\n"
                       "    match o { _ => {} }\n}\n"),
              Founds{});
}

// An owned binding that holds a view keeps the owner lent (ADR 0056), and a value is not taken by
// `match take` while a view of it is live.
TEST(OwnershipLoans, AMatchThatOwnsItsPayloadsKeepsWhatTheyViewLent) {
    expect_rejected({
        {.text = "fn lend(edit b: Vec<u8>) -> Option<ViewMut<u8>> from b => lend(b)\n"
                 "fn f(edit b: Vec<u8>) {\n    match lend(b) {\n        .some(v) => {\n"
                 "            b.clear()\n            v[0] = 1\n        }\n"
                 "        .none => {}\n    }\n}\n",
         .found = {{.line = 5, .at = "b.clear", .code = "NX0201"}}},
        {.text = "fn f(take list: Option<Vec<u8>>) {\n    match take list {\n"
                 "        .some(v) => {\n            let w: View<u8> = v\n"
                 "            _ = w.len\n        }\n        .none => {}\n    }\n}\n",
         .found = {}},
        {.text =
             "enum Job { one(Vec<u8>), idle }\nfn glance(j: Job) -> View<u8> from j => glance(j)\n"
             "fn f(take j: Job) {\n    let w = glance(j)\n    match take j { _ => {} }\n"
             "    _ = w.len\n}\n",
         .found = {{.line = 5, .at = "j", .code = "NX0201"}}},
        // A view of what an arm owns ends with the arm.
        {.text = "fn f(take o: Option<Vec<u8>>, b: Vec<u8>) {\n    var w: View<u8> = b\n"
                 "    match take o {\n        .some(v) => {\n            let t: View<u8> = v\n"
                 "            w = t\n        }\n        .none => {}\n    }\n    _ = w.len\n}\n",
         .found = {{.line = 10, .at = "w.len", .code = "NX0202"}}},
    });
}

// ----- match edit (ADR 0056), from source -----

// What the tests above write into a graph is what a `match edit` lowers to, but for the names of
// its places in the source.
TEST(OwnershipLoans, AMatchEditLowersToBindingsThatAreLentToEdit) {
    struct Row {
        std::string_view head;
        std::string_view match;
        std::vector<std::string_view> bindings;
    };

    const std::array rows{
        Row{.head = "edit x: Option<Vec<u8>>",
            .match = "x { .some(a) => a.clear(), .none => {} }",
            .bindings = {"a"}},
        Row{.head = "edit x: Job",
            .match = "x { .both(a, b) => a.clear(), _ => {} }",
            .bindings = {"a", "b"}},
        Row{.head = "edit x: Job",
            .match = "x { .mixed(a, n, b) => resize(edit a, n), _ => {} }",
            .bindings = {"a", "b"}},
        Row{.head = "edit x: Slot",
            .match = "x.held { .some(a) => a.clear(), .none => {} }",
            .bindings = {"a"}},
        Row{.head = "edit w: ViewMut<Option<Vec<u8>>>",
            .match = "w[0] { .some(a) => a.clear(), .none => {} }",
            .bindings = {"a"}},
    };
    for (const Row& row : rows) {
        SCOPED_TRACE(row.match);
        const auto graph_text = [&row](std::string_view mode, bool edit) {
            const std::string text = std::format("{}{}fn f({}) {{\n    match {}{}\n}}\n", kHelpers,
                                                 kLent, row.head, mode, row.match);
            const flow_fixture::Lowered made =
                flow_fixture::lowered({{.path = "main", .text = text}});
            const nex::analysis::flow::Graph* written = flow_fixture::graph_of(made, "f");
            if (written == nullptr) {
                return std::string{};
            }
            const nex::analysis::flow::Graph graph =
                edit ? flow_fixture::lent(made, "f", row.bindings, nex::AccessMode::edit)
                     : *written;
            return flow_fixture::text_of(made, graph, {.spans = false, .work = false});
        };
        const std::string written = graph_text("edit ", false);
        EXPECT_FALSE(written.empty());
        EXPECT_EQ(written, graph_text("", true));
    }
}

[[nodiscard]] std::vector<std::string> codes_in(std::string_view program) {
    std::vector<std::string> codes;
    for (const Found& one : found_in(std::format("{}{}", kLent, program))) {
        codes.push_back(std::format("{} {}", one.code, one.at));
    }
    return codes;
}

// Rows 12, 13 and 16b, by every rule at once: what is done to the scrutinee, or to what it is
// reached by, while the binding is used.
TEST(OwnershipLoans, AMatchEditLendsItsScrutineeToTheLastUseOfABinding) {
    struct Row {
        std::string_view parameters;
        std::string_view before;
        std::string_view scrutinee;
        std::string_view access;
        std::string_view code;
        std::string_view at;
    };

    constexpr std::string_view kWindow{"let w: ViewMut<Option<Vec<u8>>> = p"};
    for (const Row& row : {
             Row{.parameters = kEditSlot,
                 .before = "",
                 .scrutinee = "x",
                 .access = "x = .none",
                 .code = "NX0201",
                 .at = "x = .none"},
             Row{.parameters = kEditSlot,
                 .before = "",
                 .scrutinee = "x",
                 .access = "_ = drain(edit x)",
                 .code = "NX0201",
                 .at = "x"},
             Row{.parameters = kEditSlot,
                 .before = "",
                 .scrutinee = "x",
                 .access = "_ = size(x)",
                 .code = "NX0209",
                 .at = "x"},
             Row{.parameters = kEditSlot,
                 .before = "",
                 .scrutinee = "x",
                 .access = "match x { _ => {} }",
                 .code = "NX0209",
                 .at = "x"},
             Row{.parameters = kEditSlot,
                 .before = "",
                 .scrutinee = "x",
                 .access = "match edit x { _ => {} }",
                 .code = "NX0209",
                 .at = "x"},
             Row{.parameters = kEditSlot,
                 .before = "",
                 .scrutinee = "x",
                 .access = "match edit x { .some(b) => b.clear(), .none => {} }",
                 .code = "NX0201",
                 .at = "x"},
             Row{.parameters = "take x: Option<Vec<u8>>",
                 .before = "",
                 .scrutinee = "x",
                 .access = "_ = eat(take x)",
                 .code = "NX0201",
                 .at = "x"},
             Row{.parameters = "take x: Option<Vec<u8>>",
                 .before = "",
                 .scrutinee = "x",
                 .access = "match take x { _ => {} }",
                 .code = "NX0201",
                 .at = "x"},
             Row{.parameters = "edit s: Slot",
                 .before = "",
                 .scrutinee = "s.held",
                 .access = "s.held = .none",
                 .code = "NX0201",
                 .at = "s.held = .none"},
             Row{.parameters = "edit s: Slot",
                 .before = "",
                 .scrutinee = "s.held",
                 .access = "_ = size(s.held)",
                 .code = "NX0209",
                 .at = "s.held"},
             Row{.parameters = "edit w: ViewMut<Option<Vec<u8>>>",
                 .before = "",
                 .scrutinee = "w[0]",
                 .access = "w[0] = .none",
                 .code = "NX0201",
                 .at = "w[0] = .none"},
             Row{.parameters = "edit w: ViewMut<Option<Vec<u8>>>",
                 .before = "",
                 .scrutinee = "w[0]",
                 .access = "_ = size(w[0])",
                 .code = "NX0209",
                 .at = "w"},
             Row{.parameters = "edit p: Vec<Option<Vec<u8>>>",
                 .before = "",
                 .scrutinee = "p[0]",
                 .access = "p.clear()",
                 .code = "NX0201",
                 .at = "p.clear"},
             Row{.parameters = "edit p: Vec<Option<Vec<u8>>>",
                 .before = kWindow,
                 .scrutinee = "w[0]",
                 .access = "p.clear()",
                 .code = "NX0201",
                 .at = "p.clear"},
             Row{.parameters = "edit p: Vec<Option<Vec<u8>>>",
                 .before = kWindow,
                 .scrutinee = "w[0]",
                 .access = "_ = p.len",
                 .code = "NX0209",
                 .at = "p.len"},
         }) {
        SCOPED_TRACE(std::format("match edit {}: {}", row.scrutinee, row.access));
        const auto found = [&row](std::string_view arm) {
            return codes_in(
                std::format("fn f({}) {{\n{}\nmatch edit {} {{\n.some(a) => {{\n{}\n}}\n"
                            ".none => {{}}\n}}\n}}\n",
                            row.parameters, row.before, row.scrutinee, arm));
        };
        const Conflicts refused{std::format("{} {}", row.code, row.at)};
        expect_same(found(std::format("{}\na.clear()", row.access)), refused);
        expect_same(found(std::format("{}\na = made()", row.access)), refused);
        expect_same(found(std::format("let v: ViewMut<u8> = a\n{}\nv[0] = 1", row.access)),
                    refused);
        expect_same(found(std::format("a.clear()\na = made()\n{}", row.access)), Conflicts{});
        expect_same(found(std::format("let v: ViewMut<u8> = a\nv[0] = 1\n{}", row.access)),
                    Conflicts{});
    }
}

// A match is a read of what is matched, and where an arm is lent a payload to edit it is an edit.
// So one that lends nothing may stand beside a View, as a plain match does, and not beside a
// ViewMut.
TEST(OwnershipLoans, AMatchEditThatLendsNothingReadsItsScrutinee) {
    const auto found = [](std::string_view view, std::string_view use, std::string_view match) {
        return codes_in(
            std::format("fn cell(edit o: Option<Vec<u8>>) -> ViewMut<u8> from o => cell(edit o)\n"
                        "fn f(edit x: Option<Vec<u8>>) {{\nlet v = {}\n{}\n{}\n}}\n",
                        view, match, use));
    };
    constexpr std::string_view kNone{"match edit x { .some(_) => {}, .none => {} }"};
    constexpr std::string_view kSome{"match edit x { .some(a) => a.clear(), .none => {} }"};
    expect_same(found("glance(x)", "_ = v.len", kNone), Conflicts{});
    expect_same(found("glance(x)", "_ = v.len", kSome), Conflicts{"NX0201 x"});
    for (const std::string_view match : {kNone, std::string_view{"match edit x { _ => {} }"},
                                         std::string_view{"match x { _ => {} }"}}) {
        expect_same(found("cell(edit x)", "v[0] = 1", match), Conflicts{"NX0209 x"}, match);
        expect_same(found("cell(edit x)", "", match), Conflicts{}, match);
    }
    expect_same(found("cell(edit x)", "v[0] = 1", kSome), Conflicts{"NX0201 x"});
    const auto behind = [](std::string_view view, std::string_view use, std::string_view match) {
        return codes_in(std::format("fn part(edit w: ViewMut<Option<u8>>) -> ViewMut<Option<u8>> "
                                    "from w => part(edit w)\n"
                                    "fn f(edit p: Vec<Option<u8>>) {{\n"
                                    "let w: ViewMut<Option<u8>> = p\n{}\n{}\n{}\n}}\n",
                                    view, match, use));
    };
    expect_same(behind("", "w[0] = .none", "match edit p[0] { .some(n) => { _ = n }, _ => {} }"),
                Conflicts{"NX0209 p"});
    expect_same(behind("let z = part(edit w)", "z[0] = .none",
                       "match edit w[0] { .some(n) => { _ = n }, _ => {} }"),
                Conflicts{"NX0209 w"});
    expect_same(behind("", "w[0] = .none", "match edit w[0] { .some(n) => { _ = n }, _ => {} }"),
                Conflicts{});
}

// Rows 9, 14 and 16a, and a whole value that is moved.
TEST(OwnershipLoans, WhatAMatchEditLendsIsNotMovedAndItsViewsGoAsFarAsThoseOfTheScrutinee) {
    const auto in_arm = [](std::string_view arm) {
        return codes_in(std::format("fn eat_one(take b: Vec<u8>) {{ }}\n"
                                    "fn f(edit x: Option<Pair>) {{\nmatch edit x {{\n"
                                    ".some(a) => {{\n{}\n}}\n.none => {{}}\n}}\n}}\n",
                                    arm));
    };
    expect_same(in_arm("let b = a"), Conflicts{"NX0211 a"});
    expect_same(in_arm("eat_one(take a.first)"), Conflicts{"NX0210 a.first"});
    expect_same(in_arm("let v: View<u8> = a.first\na.first.clear()\n_ = v.len"),
                Conflicts{"NX0201 a.first.clear"});
    expect_same(in_arm("let v: View<u8> = a.first\na.first = made()\n_ = v.len"),
                Conflicts{"NX0201 a.first = made()"});
    expect_same(codes_in("fn f(edit x: Job) {\n    match edit x {\n"
                         "        .both(a, b) => {\n            exchange(edit a, edit b)\n"
                         "            let v: View<u8> = a\n            b.clear()\n"
                         "            _ = v.len\n            a = made()\n        }\n"
                         "        _ => {}\n    }\n    x = .idle\n}\n"),
                Conflicts{});
    expect_same(codes_in("fn slice_of(edit x: Option<Vec<u8>>) -> ViewMut<u8> from x => "
                         "slice_of(edit x)\n"
                         "fn f(edit x: Option<Vec<u8>>) -> ViewMut<u8> from x {\n"
                         "    match edit x {\n        .some(a) => { return a }\n"
                         "        .none => { return slice_of(edit x) }\n    }\n}\n"),
                Conflicts{});
    expect_same(codes_in("fn f(take x: Option<Vec<u8>>, edit o: Vec<u8>) -> ViewMut<u8> from o {\n"
                         "    match edit x {\n        .some(a) => { return a }\n"
                         "        .none => { return o }\n    }\n}\n"),
                Conflicts{"NX0202 return a"});
    // What an arm gives to the match is lent on.
    const auto given = [](std::string_view after) {
        return codes_in(std::format("fn f(edit x: Option<Vec<u8>>, edit o: Vec<u8>) {{\n"
                                    "    let v: ViewMut<u8> = match edit x {{ .some(a) => a, "
                                    ".none => o }}\n{}\n}}\n",
                                    after));
    };
    expect_same(given("x = .none\nv[0] = 1"), Conflicts{"NX0201 x = .none"});
    expect_same(given("v[0] = 1\nx = .none"), Conflicts{});
    expect_same(codes_in("fn f(take x: Option<Vec<u8>>) {\n    _ = eat(take x)\n"
                         "    match edit x { _ => {} }\n}\n"),
                Conflicts{"NX0203 x"});
}

// A payload whose only cleanup is a drop block is lent as any other.
TEST(OwnershipLoans, AMatchEditLendsAPayloadWithADropBlock) {
    EXPECT_EQ(codes_in("struct Guard { n: u8, drop { } }\nfn peek_guard(g: Guard) { }\n"
                       "fn f(edit x: Option<Guard>) {\n    match edit x {\n"
                       "        .some(g) => {\n            x = .none\n            peek_guard(g)\n"
                       "        }\n        .none => {}\n    }\n}\n"),
              Conflicts{"NX0201 x = .none"});
}

// Row 16b from source: a nested `match edit` holds the outer binding.
TEST(OwnershipLoans, ANestedMatchEditHoldsTheBindingItMatches) {
    EXPECT_EQ(codes_in("fn f(edit x: Option<Option<Vec<u8>>>) {\n    match edit x {\n"
                       "        .some(a) => {\n            match edit a {\n"
                       "                .some(b) => {\n                    a = .none\n"
                       "                    b.clear()\n                }\n"
                       "                .none => {}\n            }\n        }\n"
                       "        .none => {}\n    }\n}\n"),
              Conflicts{"NX0201 a = .none"});
}

// Row 15 under `match edit`: an arm that binds nothing, or only what is copied, lends nothing.
TEST(OwnershipLoans, AMatchEditArmWithNoLentBindingLendsNothing) {
    EXPECT_EQ(codes_in("fn f(edit x: Option<Vec<u8>>) {\n    match edit x {\n"
                       "        .some(_) => { x = .none }\n        .none => {}\n    }\n}\n"),
              Conflicts{});
    EXPECT_EQ(codes_in("fn f(edit x: Option<u8>) {\n    match edit x {\n"
                       "        .some(n) => {\n            x = .none\n            _ = n\n"
                       "        }\n        .none => {}\n    }\n}\n"),
              Conflicts{});
}

// Row 13: the built-in `replace` of what is matched is a change of it. The helpers declare a
// `replace` of their own, so the program is checked without them.
TEST(OwnershipLoans, AMatchEditScrutineeIsNotReplacedWhileABindingIsLive) {
    const std::string text{"fn f(edit x: Option<Vec<u8>>) {\n    match edit x {\n"
                           "        .some(a) => {\n            _ = replace(edit x, .none)\n"
                           "            a.clear()\n        }\n        .none => {}\n    }\n}\n"};
    const analysis_fixture::Typed typed =
        analysis_fixture::type_check({{.path = "main", .text = text}});
    ASSERT_TRUE(typed.checked.resolution.diagnostics.empty());
    ASSERT_TRUE(typed.analysis.diagnostics.empty());
    const auto found =
        ownership::check(typed.checked.map, typed.checked.package, typed.checked.resolution,
                         typed.analysis, nex::kDefaultMaxDiagnostics);
    ASSERT_TRUE(found.has_value());
    ASSERT_EQ(found->size(), 1U);
    EXPECT_EQ(found->front().code.text(), "NX0201");
}

// A payload that holds a view is lent, but not assigned.
TEST(OwnershipLoans, AMatchEditBindingThatHoldsAViewIsNotAssigned) {
    EXPECT_EQ(
        codes_in("fn f(edit p: Vec<u8>, edit q: Vec<u8>) {\n"
                 "    var m = maybe_mut(edit p)\n    let w: ViewMut<u8> = q\n    match edit m {\n"
                 "        .some(a) => { a = w }\n        .none => {}\n    }\n}\n"),
        Conflicts{"NX0207 a = w"});
}

}  // namespace
