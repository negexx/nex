// What may not be moved (NX0210 and NX0211): a part of a value, and what the function does not own
// (reference, Implicit transfer sites, Partial moves, and Bounds-checked indexing and get; ADR
// 0017). And the arrays of a body that may not hold a view (NX0208; ADR 0019 and ADR 0022). Each
// expected code, place and text is written from them by hand.
#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/moves.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis_fixture.hpp"
#include "expect_same.hpp"
#include "flow_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ostream>
#include <print>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

namespace flow = nex::analysis::flow;
namespace ownership = nex::analysis::ownership;

using flow_fixture::Draft;

// On lines of their own before each program.
constexpr std::string_view kHelpers{
    "import std.fs.{File, IoError}\n"
    "struct Pair { first: Vec<u8>, second: Vec<u8> }\n"
    "struct Holder { result: Result<File, IoError> }\n"
    "enum Failure { because(Vec<u8>), unknown }\n"
    "struct Outcome { result: Result<Vec<u8>, Failure> }\n"
    "enum Search { found(Vec<u8>), at(usize), none }\n"
    "enum Two { both(Vec<u8>, Vec<u8>), none }\n"
    "fn keep<T>(take value: T) { }\n"
    "fn peek(packet: Vec<u8>) { }\n"
    "fn make_pair() -> Pair => make_pair()\n"
    "fn search() -> Search => search()\n"
    "fn two() -> Two => two()\n"
    "fn attempt() -> Vec<u8> throws(Failure) { return attempt()? }\n"
    "fn see(views: View<View<u8>>) { }\n"};

constexpr std::string_view kElement{"an element cannot be moved out of its array or Vec"};
constexpr std::string_view kField{"a field cannot be moved out of its value"};
constexpr std::string_view kLentByPattern{"`b` is lent by its pattern, so it cannot be moved"};
constexpr std::string_view kPayload{
    "a payload cannot be moved out of a value that is only borrowed here"};
constexpr std::string_view kViewArray{"an array cannot hold views unless it is static data"};
constexpr std::string_view kBorrowed{"a borrowed value cannot be moved out of its place"};

[[nodiscard]] std::string lent(std::string_view name) {
    return std::format("`{}` is lent to this function, so it cannot be moved", name);
}

// One diagnostic: its line in the program after the helpers, the text it points at, its code and
// its message.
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

[[nodiscard]] Found held(std::int64_t line, std::string_view at, std::string_view message) {
    return {.line = line, .at = std::string{at}, .code = "NX0208", .message = std::string{message}};
}

[[nodiscard]] Found partial(std::int64_t line, std::string_view at, std::string_view message) {
    return {.line = line, .at = std::string{at}, .code = "NX0210", .message = std::string{message}};
}

[[nodiscard]] Found borrowed(std::int64_t line, std::string_view at, std::string_view message) {
    return {.line = line, .at = std::string{at}, .code = "NX0211", .message = std::string{message}};
}

[[nodiscard]] Found used(std::int64_t line, std::string_view at, std::string_view name) {
    return {.line = line,
            .at = std::string{at},
            .code = "NX0203",
            .message = std::format("`{}` is used after it was moved", name)};
}

// What the checker says of the program, which must have no other error.
[[nodiscard]] Founds found_in(std::string_view program,
                              std::size_t limit = nex::kDefaultMaxDiagnostics,
                              const std::vector<names_fixture::Module>& others = {}) {
    const std::string text = std::format("{}{}", kHelpers, program);
    std::vector<names_fixture::Module> modules{{.path = "main", .text = text}};
    modules.append_range(others);
    const analysis_fixture::Typed typed = analysis_fixture::type_check(std::move(modules));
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

// ----- Parts of a value -----

TEST(OwnershipPlaces, AnElementIsNotMovedOutWhateverOwnsTheRoot) {
    expect_rejected({
        {.text = "fn f(take files: Vec<File>) {\n    let g = files[0]\n}\n",
         .found = borrowed(2, "files[0]", kElement)},
        {.text = "fn f(files: Vec<File>) {\n    let g = files[0]\n}\n",
         .found = borrowed(2, "files[0]", kElement)},
        {.text = "fn f(edit files: Vec<File>) {\n    keep(take files[0])\n}\n",
         .found = borrowed(2, "files[0]", kElement)},
        {.text = "fn f(take pairs: [Vec<u8>; 2]) -> Vec<u8> {\n    return pairs[1]\n}\n",
         .found = borrowed(2, "pairs[1]", kElement)},
    });
}

TEST(OwnershipPlaces, AFieldIsNotMovedOutWhateverOwnsTheRoot) {
    expect_rejected({
        {.text = "fn f(edit pair: Pair) -> Vec<u8> {\n    return pair.first\n}\n",
         .found = partial(2, "pair.first", kField)},
        {.text = "fn f(pair: Pair) {\n    let first = pair.first\n}\n",
         .found = partial(2, "pair.first", kField)},
        {.text = "fn f() {\n    let first = make_pair().first\n}\n",
         .found = partial(2, "make_pair().first", kField)},
    });
}

// Of a mixed path, the last step decides (ADR 0017, clarification 3).
TEST(OwnershipPlaces, TheLastStepOfAPathDecidesTheCode) {
    expect_rejected({
        {.text = "fn f(take pairs: Vec<Pair>) {\n    let first = pairs[0].first\n}\n",
         .found = partial(2, "pairs[0].first", kField)},
        {.text = "struct Files { list: Vec<File> }\n"
                 "fn f(take files: Files) {\n    let first = files.list[0]\n}\n",
         .found = borrowed(3, "files.list[0]", kElement)},
    });
}

// ----- Payloads -----

// A payload of a place is lent to its binding, whoever owns the place, and a move of the binding is
// refused (ADR 0056, rows 1 and 9).
TEST(OwnershipPlaces, APatternLendsAPayloadThatIsNotCopy) {
    for (const std::string_view parameter : {"take s: Search", "edit s: Search", "s: Search"}) {
        const auto program = [parameter](std::string_view arm) {
            return std::format("fn f({}) {{\n    match s {{\n        .found(b) => {}\n"
                               "        _ => {{ }}\n    }}\n}}\n",
                               parameter, arm);
        };
        EXPECT_EQ(found_in(program("peek(b)")), Founds{});
        EXPECT_EQ(found_in(program("keep(take b)")), (Founds{borrowed(3, "b", kLentByPattern)}));
        EXPECT_EQ(found_in(program("{ let c = b }")), (Founds{borrowed(3, "b", kLentByPattern)}));
    }
    expect_rejected({
        // `match take` of it is a move too (row 6).
        {.text = "fn f(take o: Option<Search>) {\n"
                 "    match o {\n        .some(b) => match take b { _ => { } }\n"
                 "        .none => { }\n    }\n}\n",
         .found = borrowed(3, "b", kLentByPattern)},
        {.text = "fn f(take o: Option<Vec<u8>>) -> Vec<u8> {\n"
                 "    match o {\n        .some(b) => { return b }\n"
                 "        .none => { return new() }\n    }\n}\n"
                 "fn new() -> Vec<u8> => new()\n",
         .found = borrowed(3, "b", kLentByPattern)},
        // A part of it is no value of its own.
        {.text =
             "fn f(take o: Option<Pair>) {\n"
             "    match o {\n        .some(p) => keep(take p.first)\n        .none => { }\n    }\n}\n",
         .found = partial(3, "p.first", kField)},
        {.text =
             "fn f(take o: Option<Vec<Vec<u8>>>) {\n"
             "    match o {\n        .some(l) => keep(take l[0])\n        .none => { }\n    }\n}\n",
         .found = borrowed(3, "l[0]", kElement)},
        // Nor is what ? would take out of it.
        {.text = "fn f(take o: Option<Result<File, IoError>>) throws(IoError) {\n"
                 "    match o {\n        .some(b) => keep(b?)\n        .none => { }\n    }\n}\n",
         .found = borrowed(3, "b", kLentByPattern)},
        // In a generic function a payload of T is not known to be Copy.
        {.text =
             "fn f<T>(take o: Option<T>) {\n"
             "    match o {\n        .some(b) => keep(take b)\n        .none => { }\n    }\n}\n",
         .found = borrowed(3, "b", kLentByPattern)},
    });
    // An arm owns the payloads of a temporary.
    EXPECT_EQ(
        found_in(
            "fn f() {\n"
            "    match search() {\n        .found(b) => keep(take b)\n        _ => { }\n    }\n"
            "}\n"),
        Founds{});
}

TEST(OwnershipPlaces, EachPayloadThatAPatternBindsIsOfItsOwn) {
    // An arm owns the payloads of a temporary (ADR 0056).
    EXPECT_EQ(found_in(R"(fn f() {
    match two() {
        .both(a, b) => keep(take a)
        .none => { }
    }
})"),
              Founds{});
    // And is lent those of a place, which is there after the match.
    EXPECT_EQ(found_in(R"(fn f(take t: Two) {
    match t {
        .both(a, b) => { }
        .none => { }
    }
    keep(take t)
})"),
              Founds{});
    EXPECT_EQ(found_in(R"(fn f(take t: Two) {
    match t {
        .both(b, c) => two_of(take b, take c)
        .none => { }
    }
}
fn two_of<A, B>(take a: A, take b: B) { })"),
              (Founds{borrowed(3, "b", kLentByPattern),
                      borrowed(3, "c", "`c` is lent by its pattern, so it cannot be moved")}));
}

TEST(OwnershipPlaces, AQuestionOrACatchDoesNotTakeAPayloadThroughALoan) {
    expect_rejected({
        {.text = "fn f(take holder: Holder) throws(IoError) {\n"
                 "    let file = holder.result?\n    file.close()?\n}\n",
         .found = partial(2, "holder.result?", kPayload)},
        {.text = "fn f(take list: Vec<Result<File, IoError>>) throws(IoError) {\n"
                 "    let file = list[0]?\n    file.close()?\n}\n",
         .found = partial(2, "list[0]?", kPayload)},
        {.text = "fn f(holder: Holder, take spare: File) {\n"
                 "    let file = holder.result catch spare\n}\n",
         .found = partial(2, "holder.result catch spare", kPayload)},
        // The success and the error are two payloads, taken by one operator.
        {.text = "fn f(take outcome: Outcome) throws(Failure) {\n"
                 "    let b = outcome.result?\n}\n",
         .found = partial(2, "outcome.result?", kPayload)},
    });
}

// ----- What is lent -----

TEST(OwnershipPlaces, AParameterThatIsNotTakeIsNotMoved) {
    expect_rejected({
        {.text = "fn f(edit packet: Vec<u8>) {\n    keep(take packet)\n}\n",
         .found = borrowed(2, "packet", lent("packet"))},
        {.text = "fn f(packet: Vec<u8>) -> Vec<u8> {\n    return packet\n}\n",
         .found = borrowed(2, "packet", lent("packet"))},
        {.text = "fn f(read packet: Vec<u8>) {\n    let p = packet\n}\n",
         .found = borrowed(2, "packet", lent("packet"))},
        {.text = "fn f(edit w: ViewMut<u8>) -> ViewMut<u8> {\n    return w\n}\n",
         .found = borrowed(2, "w", lent("w"))},
        {.text = "fn f(edit w: ViewMut<u8>) {\n    let w2: ViewMut<u8> = w\n}\n",
         .found = borrowed(2, "w", lent("w"))},
        {.text = "fn f<T>(value: T) {\n    keep(take value)\n}\n",
         .found = borrowed(2, "value", lent("value"))},
        {.text = "struct Box { item: Vec<u8>\n    fn copy() -> Box {\n        return self\n    }\n"
                 "}\n",
         .found = borrowed(3, "self", lent("self"))},
    });
}

TEST(OwnershipPlaces, HandlingOrDiscardingALentResultMovesIt) {
    expect_rejected({
        {.text = "fn f(r: Result<File, IoError>) throws(IoError) {\n"
                 "    let file = r?\n    file.close()?\n}\n",
         .found = borrowed(2, "r", lent("r"))},
        {.text = "fn f(r: Result<File, IoError>, take x: File) {\n    let file = r catch x\n}\n",
         .found = borrowed(2, "r", lent("r"))},
        {.text = "fn f(r: Result<File, IoError>) {\n    _ = r\n}\n",
         .found = borrowed(2, "r", lent("r"))},
    });
}

// ----- A whole value that is borrowed -----

TEST(OwnershipPlaces, APatternDoesNotBindAWholeBorrowedValue) {
    expect_rejected({
        {.text = "fn f(take r: Search) {\n    match r {\n        s => keep(take s)\n    }\n}\n",
         .found = partial(3, "s", kBorrowed)},
        {.text = "fn f(r: Search) {\n    match r {\n        s => keep(take s)\n    }\n}\n",
         .found = borrowed(3, "s", kBorrowed)},
        {.text = "fn f(edit r: Search) {\n    match r {\n        s => keep(take s)\n    }\n}\n",
         .found = borrowed(3, "s", kBorrowed)},
        {.text =
             "fn f() {\n    let r = search()\n    match r {\n        s => keep(take s)\n    }\n}\n",
         .found = partial(4, "s", kBorrowed)},
        {.text = "fn f(take list: Vec<Search>) {\n    match list[0] {\n        g => keep(take g)\n"
                 "    }\n}\n",
         .found = borrowed(3, "g", kBorrowed)},
        {.text =
             "struct Held { search: Search }\n"
             "fn f(held: Held) {\n    match held.search {\n        b => keep(take b)\n    }\n}\n",
         .found = partial(4, "b", kBorrowed)},
    });
}

// No source lowers to a loan of a loan, so only a graph shows that both are followed.
TEST(OwnershipPlaces, ALoanOfALoanIsFollowedToItsPlace) {
    struct Row {
        std::optional<nex::AccessMode> mode;
        std::vector<flow::Projection> way;
        std::string_view code;
    };

    const std::vector<Row> rows{
        {.mode = nex::AccessMode::edit, .way = {}, .code = "NX0211"},
        {.mode = nex::AccessMode::take, .way = {}, .code = "NX0210"},
        {.mode = nex::AccessMode::edit,
         .way = {{.kind = flow::ProjectionKind::field, .name = "first"}},
         .code = "NX0210"},
    };
    for (const auto& [mode, way, code] : rows) {
        Draft draft;
        const flow::LocalId root = draft.add_local(flow::LocalKind::parameter, "r");
        draft.graph().locals.back().mode = mode;
        const flow::TempId outer = draft.add_temp({}, false);
        const flow::TempId inner = draft.add_temp({}, false);
        for (flow::Temp& temp : draft.graph().temps) {
            temp.kind = flow::TempKind::loan;
        }
        const flow::TempId moved = draft.add_temp({}, true);
        const flow::BlockId entry = draft.add_block();
        draft.emit(entry, flow::Read{.result = outer,
                                     .access = flow::Access::borrow_read,
                                     .place = {.root = root, .projections = way}});
        draft.emit(entry, flow::Read{.result = inner,
                                     .access = flow::Access::borrow_read,
                                     .place = {.root = outer, .projections = {}}});
        draft.emit(entry, flow::Read{.result = moved,
                                     .access = flow::Access::move,
                                     .pattern = true,
                                     .place = {.root = inner, .projections = {}}});
        draft.end(entry, flow::ReturnTerminator{});
        const nex::names::Resolution resolution{};
        const ownership::detail::Findings findings = ownership::detail::check_moves(
            draft.graph(), resolution, nex::kDefaultMaxDiagnostics, {.with_drop_block = {}});
        ASSERT_EQ(findings.kept.size(), 1U);
        EXPECT_EQ(findings.kept.front().code.text(), code);
        EXPECT_EQ(findings.kept.front().message, kBorrowed);
    }
}

// No source lowers to a pattern that moves a payload, which is not to pass for a ? that does.
TEST(OwnershipPlaces, AReadOfAPatternMovesNoPayload) {
    for (const bool pattern : {true, false}) {
        Draft draft;
        const flow::LocalId held = draft.add_local(flow::LocalKind::scrutinee, "");
        const flow::TempId moved = draft.add_temp({}, true);
        const flow::BlockId entry = draft.add_block();
        draft.emit(entry,
                   flow::Read{.result = moved,
                              .access = flow::Access::move,
                              .pattern = pattern,
                              .place = {.root = held,
                                        .projections = {{.kind = flow::ProjectionKind::payload,
                                                         .name = "some"}}}});
        draft.end(entry, flow::ReturnTerminator{});
        const ownership::detail::MoveRules rules{draft.graph(), {.with_drop_block = {}}};
        const auto& read =
            std::get<flow::Read>(draft.graph().blocks.front().instructions.front().data);
        const auto refused = rules.rejected(read, {});
        ASSERT_EQ(refused.has_value(), pattern);
        if (refused) {
            EXPECT_EQ(refused->code.text(), "NX0210");
        }
    }
}

// ----- What may be moved -----

TEST(OwnershipPlaces, WhatTheFunctionOwnsIsMoved) {
    expect_clean({
        "fn f() {\n    match search() {\n        s => keep(take s)\n    }\n}\n",
        R"(fn f(take a: Search, take b: Search, k: Option<u8>) {
    match match k { .some(_) => a, .none => b } {
        v => keep(take v)
    }
}
)",
        R"(fn f(take r: Result<File, IoError>) throws(IoError) {
    let file = r?
    file.close()?
}
)",
        "fn f() -> Vec<u8> throws(Failure) {\n    return attempt()?\n}\n",
        "fn f(take r: Result<File, IoError>, take x: File) {\n    let file = r catch x\n}\n",
        R"(fn f(take r: Result<Vec<u8>, Failure>, take x: Vec<u8>) {
    let b = r catch |e| {
        keep(take e)
        return
    }
}
)",
        R"(struct Box { item: Vec<u8>
    take fn same() -> Box {
        return self
    }
}
)",
        R"(fn f(edit packet: Vec<u8>) -> ViewMut<u8> {
    let w: ViewMut<u8> = packet
    return w
}
)",
    });
}

TEST(OwnershipPlaces, WhatIsCopiedOrOnlyReadIsNoMove) {
    expect_clean({
        R"(fn f(s: Search) -> bool {
    return match s {
        .found(_) => true
        _ => false
    }
}
)",
        R"(fn f(s: Search) -> usize {
    return match s {
        .at(n) => n
        _ => 0
    }
}
)",
        R"(fn f(r: Result<View<u8>, IoError>) -> usize {
    return match r {
        .ok(data) => data.len
        .err(_) => 0
    }
}
)",
        "fn f(take r: Search) {\n    match r {\n        _ => { }\n    }\n    keep(take r)\n}\n",
        R"(fn f(pair: Pair, list: Vec<Pair>) {
    peek(pair.first)
    peek(list[0].second)
}
)",
        "fn f(list: Vec<u8>, n: usize) -> u8 {\n    let m = n\n    return list[m]\n}\n",
    });
}

// ----- Arrays of views -----

TEST(OwnershipPlaces, AnArrayOfViewsThatIsNotStaticDataIsRefused) {
    expect_rejected({
        {.text = "fn f() {\n    let names = [\"a\", \"b\"]\n}\n",
         .found = held(2, R"(["a", "b"])", kViewArray)},
        {.text = "fn f(input: View<u8>) {\n    let list = [input]\n}\n",
         .found = held(2, "[input]", kViewArray)},
        {.text = "fn f(v: View<u8>) {\n    see([v])\n}\n", .found = held(2, "[v]", kViewArray)},
        {.text = "fn f(v: View<u8>) -> usize {\n    return [v][0].len\n}\n",
         .found = held(2, "[v]", kViewArray)},
        {.text = "fn f(v: View<u8>) {\n    let o: Option<View<u8>> = .some(v)\n    _ = [o]\n}\n",
         .found = held(3, "[o]", kViewArray)},
    });
}

TEST(OwnershipPlaces, AnArrayOfViewsThatIsStaticDataOrOfNoViewIsAccepted) {
    expect_clean({
        "fn f() -> usize {\n    let names: View<str> = [\"a\", \"b\"]\n    return names.len\n}\n",
        "fn f(n: u8) -> usize {\n    let bytes = [n, 2]\n    return bytes.len\n}\n",
    });
}

TEST(OwnershipPlaces, AnArrayOfViewsInCodeThatIsNotReachedIsSilent) {
    expect_clean({"fn f(v: View<u8>) {\n    return\n    let list = [v]\n}\n"});
}

TEST(OwnershipPlaces, AnArrayOfViewsCountsPastTheLimit) {
    constexpr std::string_view kProgram{R"(fn f(v: View<u8>, pair: Pair) {
    keep(take pair.first)
    keep(take pair.second)
    _ = [v]
})"};
    const Founds all{partial(2, "pair.first", kField), partial(3, "pair.second", kField),
                     held(4, "[v]", kViewArray)};
    EXPECT_EQ(found_in(kProgram), all);
    EXPECT_EQ(found_in(kProgram, 1), (Founds{all[0],
                                             {.line = 3,
                                              .at = "pair.second",
                                              .code = "NX0105",
                                              .message = "2 further errors were not reported"}}));
}

// A view, and an Option or a Result of one, is a value like any other: it is bound, assigned,
// stored, chosen by a match or a catch, read and discarded.
TEST(OwnershipPlaces, AViewIsBoundStoredAndChosenFreely) {
    expect_clean({
        std::string_view{
            "fn f(v: View<u8>) -> usize {\n    let p = v\n    var q = p\n    let r = p\n    q = r\n"
            "    _ = p\n    return p.len + q.len\n}\n"},
        std::string_view{
            "fn f(v: View<u8>) {\n    _ = Option.some(v)\n    var o: Option<View<u8>> = .some(v)\n"
            "    o = .none\n    let p = o\n    _ = o\n}\n"},
        std::string_view{"fn f(v: View<u8>, s: Search) -> usize {\n    let p = match s {\n"
                         "        .none => v\n        _ => v[1..]\n    }\n    return p.len\n}\n"},
        std::string_view{"fn f(v: View<u8>) -> usize {\n"
                         "    let r: Result<View<u8>, Failure> = .err(.unknown)\n"
                         "    let p = r catch v\n    return p.len\n}\n"},
        std::string_view{"fn f() {\n    let o: Option<View<u8>> = .none\n    match o {\n"
                         "        .some(q) => { }\n        .none => { }\n    }\n}\n"},
    });
}

// ----- With what is used after it was moved -----

TEST(OwnershipPlaces, ARejectedMoveMovesNothing) {
    EXPECT_EQ(found_in(R"(fn f(edit packet: Vec<u8>) {
    keep(take packet)
    peek(packet)
})"),
              (Founds{borrowed(2, "packet", lent("packet"))}));
    EXPECT_EQ(found_in(R"(fn f(take pairs: Vec<Pair>, n: usize) {
    for _ in 0..n {
        let first = pairs[0].first
    }
    keep(take pairs)
})"),
              (Founds{partial(3, "pairs[0].first", kField)}));
}

TEST(OwnershipPlaces, ARejectedMoveIsAUse) {
    EXPECT_EQ(found_in(R"(fn f(take pairs: Vec<Pair>) {
    keep(take pairs)
    let first = pairs[0].first
})"),
              (Founds{used(3, "pairs", "pairs"), partial(3, "pairs[0].first", kField)}));
}

TEST(OwnershipPlaces, CodeThatIsNotReachedIsSilent) {
    expect_clean({"fn f(packet: Vec<u8>, pair: Pair) {\n    return\n    keep(take packet)\n"
                  "    keep(take pair.first)\n}\n"});
}

TEST(OwnershipPlaces, TheLimitCountsBothKindsInSourceOrder) {
    constexpr std::string_view kProgram{R"(fn f(take a: Vec<u8>, pair: Pair) {
    keep(take pair.first)
    keep(take a)
    keep(take a)
    keep(take pair.second)
    keep(take pair)
})"};
    const Founds all{partial(2, "pair.first", kField), used(4, "a", "a"),
                     partial(5, "pair.second", kField), borrowed(6, "pair", lent("pair"))};
    const auto note = [](std::int64_t line, std::string_view at, std::string_view message) {
        return Found{
            .line = line, .at = std::string{at}, .code = "NX0105", .message = std::string{message}};
    };
    EXPECT_EQ(found_in(kProgram), all);
    EXPECT_EQ(found_in(kProgram, nex::kNoDiagnosticLimit), all);
    EXPECT_EQ(found_in(kProgram, 1),
              (Founds{all[0], note(4, "a", "3 further errors were not reported")}));
    EXPECT_EQ(
        found_in(kProgram, 2),
        (Founds{all[0], all[1], note(5, "pair.second", "2 further errors were not reported")}));
}

// The use and the refused `?` begin at one byte, and the `?` ends one later. The use comes first,
// and the note has the whole span of the first that is left out.
TEST(OwnershipPlaces, TheNoteHasTheWholeSpanOfAMoveThatBeginsWithAUse) {
    constexpr std::string_view kProgram{R"(fn f(take holder: Holder, pair: Pair) throws(IoError) {
    keep(take pair.first)
    keep(take holder)
    let file = holder.result?
})"};
    const Found first = partial(2, "pair.first", kField);
    const Found use = used(4, "holder.result", "holder");
    const Found refused = partial(4, "holder.result?", kPayload);
    const auto note = [](std::string_view at, std::string_view message) {
        return Found{
            .line = 4, .at = std::string{at}, .code = "NX0105", .message = std::string{message}};
    };
    EXPECT_EQ(found_in(kProgram), (Founds{first, use, refused}));
    EXPECT_EQ(found_in(kProgram, 1),
              (Founds{first, note("holder.result", "2 further errors were not reported")}));
    EXPECT_EQ(found_in(kProgram, 2),
              (Founds{first, use, note("holder.result?", "1 further error was not reported")}));
}

// ----- With what is not mutable -----

[[nodiscard]] Found immutable(std::int64_t line, std::string_view at, std::string_view name) {
    return {.line = line,
            .at = std::string{at},
            .code = "NX0207",
            .message = std::format("`{}` is not a `var` binding, so it cannot be changed", name)};
}

[[nodiscard]] Found left_out(std::int64_t line, std::string_view at) {
    return {.line = line,
            .at = std::string{at},
            .code = "NX0105",
            .message = "1 further error was not reported"};
}

TEST(OwnershipPlaces, TheLimitCountsMovesAndMutationsTogetherInSourceOrder) {
    constexpr std::string_view kMoveFirst{R"(fn f(take a: Vec<u8>) {
    let n: usize = 0
    keep(take a)
    keep(take a)
    n = 1
})"};
    const Founds move_first{used(4, "a", "a"), immutable(5, "n = 1", "n")};
    EXPECT_EQ(found_in(kMoveFirst), move_first);
    EXPECT_EQ(found_in(kMoveFirst, 1), (Founds{move_first[0], left_out(5, "n = 1")}));

    constexpr std::string_view kMoveLast{R"(fn f(take a: Vec<u8>) {
    let n: usize = 0
    n = 1
    keep(take a)
    keep(take a)
})"};
    EXPECT_EQ(found_in(kMoveLast, 1), (Founds{immutable(3, "n = 1", "n"), left_out(5, "a")}));
}

// One access has one diagnostic: what is not mutable comes before a use of what was moved.
TEST(OwnershipPlaces, AnAccessThatBothRefuseIsReportedAsNotMutable) {
    constexpr std::string_view kOne{R"(fn reset(edit b: Vec<u8>) { }
fn f(take b: Vec<u8>) {
    let a = b
    keep(take a)
    reset(a)
})"};
    EXPECT_EQ(found_in(kOne), (Founds{immutable(5, "a", "a")}));
    // The dropped one is not counted, whether or not the limit has room for it.
    constexpr std::string_view kPast{R"(fn reset(edit b: Vec<u8>) { }
fn f(take b: Vec<u8>) {
    let n: usize = 0
    n = 1
    let a = b
    keep(take a)
    reset(a)
})"};
    EXPECT_EQ(found_in(kPast, 1), (Founds{immutable(4, "n = 1", "n"), left_out(7, "a")}));
    EXPECT_EQ(found_in(kPast), (Founds{immutable(4, "n = 1", "n"), immutable(7, "a", "a")}));
}

// With an access that is not mutable too, a value past the limit counts once, as its reports are
// not worked out.
TEST(OwnershipPlaces, TheNoteCountsAValuePastTheLimitOnceBesideAMutation) {
    constexpr std::string_view kProgram{
        R"(fn f(take a: Vec<u8>, take b: Vec<u8>, take c: Vec<u8>, take d: Vec<u8>) {
    let n: usize = 0
    keep(take a)
    keep(take a)
    keep(take b)
    keep(take b)
    keep(take c)
    keep(take c)
    c = d
    keep(take c)
    keep(take c)
    n = 1
})"};
    EXPECT_EQ(found_in(kProgram, 1), (Founds{used(4, "a", "a"),
                                             {.line = 6,
                                              .at = "b",
                                              .code = "NX0105",
                                              .message = "3 further errors were not reported"}}));
}

// ----- Field moves (ADR 0055) -----

// The code and message of what is refused in f.
[[nodiscard]] std::vector<std::string> refused_in_f(std::string_view program) {
    const flow_fixture::Lowered made =
        flow_fixture::lowered({{.path = "main", .text = std::format("{}{}", kHelpers, program)}});
    const flow::Graph* graph = flow_fixture::graph_of(made, "f");
    if (graph == nullptr) {
        ADD_FAILURE() << "no graph of f\n" << program;
        return {};
    }
    const ownership::detail::Findings findings =
        ownership::detail::check_moves(*graph, made.typed.checked.resolution,
                                       nex::kDefaultMaxDiagnostics, {.with_drop_block = {}});
    std::vector<std::string> refused;
    refused.reserve(findings.kept.size());
    for (const ownership::detail::Violation& violation : findings.kept) {
        refused.push_back(std::format("{} {}", violation.code.text(), violation.message));
    }
    return refused;
}

TEST(OwnershipPlaces, AFieldOfAnOwnedValueMovesOut) {
    for (const std::string_view program : {
             "fn f(take pair: Pair) { keep(take pair.first) }\n",
             "fn f() {\n    let pair = make_pair()\n    keep(take pair.first)\n}\n",
             "fn f() {\n    var pair = make_pair()\n    keep(take pair.first)\n}\n",
         }) {
        EXPECT_EQ(refused_in_f(program), std::vector<std::string>{}) << program;
    }
}

TEST(OwnershipPlaces, NoOtherPartMovesOut) {
    const std::string field = std::format("NX0210 {}", kField);
    for (const std::string_view program : {
             "fn f(pair: Pair) { keep(take pair.first) }\n",
             "fn f(edit pair: Pair) { keep(take pair.first) }\n",
             "struct Outer { pair: Pair }\nfn f(take o: Outer) { keep(take o.pair.first) }\n",
             "fn f() { keep(make_pair().first) }\n",
             "fn f(take pairs: Vec<Pair>) { keep(take pairs[0].first) }\n",
         }) {
        EXPECT_EQ(refused_in_f(program), std::vector<std::string>{field}) << program;
    }
}

// ----- Structs with a drop block (ADR 0057) -----

constexpr std::string_view kBlocked{"a field cannot be moved out of a struct with a `drop` block"};

// On one line before the function of each program.
constexpr std::string_view kGuard{"struct Guard { log: Vec<u8>, slot: Option<Vec<u8>>, file: File, "
                                  "outcome: Result<Vec<u8>, Failure>, size: usize, drop { } "};

// ADR 0055 row 9 and ADR 0057 row 16: by each form of a field move, in any function.
TEST(OwnershipPlaces, NoFieldMovesOutOfAStructWithADropBlock) {
    struct Row {
        std::string_view function;
        std::string_view at;
    };

    for (
        const auto& [function, at] : {
            Row{.function = "fn f(take g: Guard) { keep(take g.log) }", .at = "g.log"},
            Row{.function =
                    "fn f(take g: Guard, take b: Vec<u8>) {\n var own = g\n keep(take own.log)\n own.log = b\n}",
                .at = "own.log"},
            Row{.function = "fn f(take g: Guard) -> Vec<u8> { return g.log }", .at = "g.log"},
            Row{.function = "fn f(take g: Guard) { let log = g.log }", .at = "g.log"},
            Row{.function = "fn f(take g: Guard) throws(IoError) { g.file.close()? }",
                .at = "g.file.close"},
            Row{.function = "fn f(take g: Guard) {\n match take g.slot {\n"
                            " .some(v) => keep(take v)\n .none => { }\n }\n}",
                .at = "g.slot"},
            Row{.function = "fn f(take o: Option<Guard>) {\n match take o {\n"
                            " .some(g) => keep(take g.log)\n .none => { }\n }\n}",
                .at = "g.log"},
        }) {
        const Founds found = found_in(std::format("{}}}\n{}\n", kGuard, function));
        ASSERT_EQ(found.size(), 1U) << function;
        expect_same(found.front().at, at);
        expect_same(found.front().code, "NX0210", function);
        expect_same(found.front().message, kBlocked, function);
    }
    // Its own take fn, which is no way around the block.
    for (const std::string_view field : {"log", "self.log"}) {
        expect_same(found_in(std::format("{}\n take fn into() -> Vec<u8> {{ return {} }}\n}}\n",
                                         kGuard, field)),
                    Founds{partial(2, field, kBlocked)});
    }
}

// An operand of `?` and of `catch` is moved as well.
TEST(OwnershipPlaces, NoPayloadMovesOutOfAFieldOfAStructWithADropBlock) {
    for (const std::string_view function : {
             "fn f(take g: Guard) -> Vec<u8> throws(Failure) { return g.outcome? }",
             "fn f(take g: Guard, take b: Vec<u8>) -> Vec<u8> { return g.outcome catch b }",
         }) {
        const Founds found = found_in(std::format("{}}}\n{}\n", kGuard, function));
        ASSERT_EQ(found.size(), 1U) << function;
        EXPECT_EQ(found.front().code, "NX0210") << function;
    }
}

// The block is a fact of the struct, whatever its type arguments are.
TEST(OwnershipPlaces, NoFieldMovesOutOfAnInstanceOfAGenericStructWithADropBlock) {
    constexpr std::string_view kShelf{"struct Shelf<T> { item: T, other: Vec<u8>, drop { } }\n"};
    for (const auto& [function, at] : {
             std::pair{"fn f(take s: Shelf<u8>) { keep(take s.other) }\n", "s.other"},
             std::pair{"fn f(take s: Shelf<Vec<u8>>) { keep(take s.item) }\n", "s.item"},
             std::pair{"fn f<U>(take s: Shelf<U>) { keep(take s.item) }\n", "s.item"},
             std::pair{"fn f(take log: Vec<u8>) {\n let s = Shelf { item: true, other: log }\n"
                       " keep(take s.other)\n}\n",
                       "s.other"},
         }) {
        const Founds found = found_in(std::format("{}{}", kShelf, function));
        ASSERT_EQ(found.size(), 1U) << function;
        EXPECT_EQ(found.front().at, at);
        EXPECT_EQ(found.front().message, kBlocked);
    }
}

// The module that declares it has the block, and no body in this one shows it.
TEST(OwnershipPlaces, NoFieldMovesOutOfAStructOfAnotherModuleWithADropBlock) {
    const std::vector<names_fixture::Module> others{
        {.path = "guards",
         .text = "pub struct Guard { pub log: Vec<u8>, drop { } }\n"
                 "pub struct Plain { pub log: Vec<u8> }\n"}};
    EXPECT_EQ(found_in("import guards.{Guard, Plain}\n"
                       "fn f(take g: Guard) { keep(take g.log) }\n"
                       "fn g(take p: Plain) { keep(take p.log) }\n"
                       "fn h(take g: Guard) { keep(take g) }\n",
                       nex::kDefaultMaxDiagnostics, others),
              (Founds{partial(2, "g.log", kBlocked)}));
}

// ADR 0057 row 15: never Copy, whatever its fields are.
TEST(OwnershipPlaces, AValueWithADropBlockIsNotCopied) {
    for (const auto& [function, at, name] : {
             std::tuple{"fn f(take c: Count) { keep(take c)\n keep(take c) }\n", "c", "c"},
             std::tuple{"fn f() { let c = Count { n: 1 }\n let d = c\n peek_at(c) }\n", "c", "c"},
             std::tuple{"fn f(take o: Option<Count>) { keep(take o)\n keep(take o) }\n", "o", "o"},
         }) {
        const Founds found = found_in(std::format(
            "struct Count {{ n: usize, drop {{ }} }}\nfn peek_at(c: Count) {{ }}\n{}", function));
        ASSERT_EQ(found.size(), 1U) << function;
        EXPECT_EQ(found.front(), used(found.front().line, at, name)) << function;
    }
}

// The whole value moves like any other, out of a field of a struct that has no block too.
TEST(OwnershipPlaces, AWholeValueWithADropBlockMoves) {
    for (const std::string_view function : {
             "fn f(take g: Guard) { keep(take g) }\n",
             "struct Outer { guard: Guard }\nfn f(take o: Outer) { keep(take o.guard) }\n",
             "fn f(edit g: Guard, take h: Guard) {\n let old = replace(edit g, take h)\n}\n",
             "fn f(edit g: Guard) { _ = replace(edit g.slot, .none) }\n",
             "fn f(take g: Guard) -> usize { return g.size }\n",
         }) {
        EXPECT_EQ(found_in(std::format("{}}}\n{}", kGuard, function)), Founds{}) << function;
    }
}

// ADR 0057 row 10.
TEST(OwnershipPlaces, ADropBlockMovesNoFieldOfItsStruct) {
    for (const auto& [statement, at] : {
             std::pair{"keep(take log)", "log"},
             std::pair{"keep(take self.log)", "self.log"},
             std::pair{"let taken = log", "log"},
             std::pair{"match take slot {\n .some(v) => keep(take v)\n .none => { }\n }", "slot"},
             std::pair{"file.close() catch { }", "file.close"},
         }) {
        const Founds found = found_in(
            std::format("struct Own {{ log: Vec<u8>, slot: Option<Vec<u8>>, file: File, drop {{\n"
                        " {}\n}} }}\n",
                        statement));
        EXPECT_EQ(found, (Founds{partial(2, at, kBlocked)})) << statement;
    }
    // A payload of a field, which `catch` takes.
    const Founds caught = found_in("struct Own { outcome: Result<Vec<u8>, Failure>, drop {\n"
                                   " keep(outcome catch bytes())\n} }\n"
                                   "fn bytes() -> Vec<u8> => bytes()\n");
    ASSERT_EQ(caught.size(), 1U);
    EXPECT_EQ(caught.front().code, "NX0210");
}

// ADR 0057 row 13.
TEST(OwnershipPlaces, ADropBlockDoesNotMoveItsSelf) {
    for (const std::string_view statement :
         {"keep(take self)", "let other = self", "_ = self", "self.shut()"}) {
        const Founds found = found_in(std::format("struct Own {{ log: Vec<u8>, drop {{\n {}\n}}\n"
                                                  "take fn shut() {{ }} }}\n",
                                                  statement));
        ASSERT_EQ(found.size(), 1U) << statement;
        EXPECT_EQ(found.front().at, "self") << statement;
        EXPECT_EQ(found.front().code, "NX0211") << statement;
        EXPECT_EQ(found.front().message, lent("self")) << statement;
    }
}

// ----- Lent bindings (ADR 0056), written into a lowered graph -----

// What is refused in f, whose pattern binding a is lent.
[[nodiscard]] std::vector<ownership::detail::Violation> refused_of_lent(std::string_view program,
                                                                        nex::AccessMode mode) {
    const flow_fixture::Lowered made =
        flow_fixture::lowered({{.path = "main", .text = std::format("{}{}", kHelpers, program)}});
    const flow::Graph graph = flow_fixture::lent(made, "f", {"a"}, mode);
    std::vector<ownership::detail::Violation> kept =
        ownership::detail::check_moves(graph, made.typed.checked.resolution,
                                       nex::kDefaultMaxDiagnostics, {.with_drop_block = {}})
            .kept;
    for (ownership::detail::Violation& violation : kept) {
        violation.replaceable = nullptr;  // it is of the graph, which ends here
    }
    return kept;
}

// That one thing is refused, with that code and message.
void expect_refused(const std::vector<ownership::detail::Violation>& refused, std::string_view code,
                    std::string_view message, std::string_view what) {
    SCOPED_TRACE(what);
    ASSERT_EQ(refused.size(), 1U);
    EXPECT_EQ(refused.front().code.text(), code);
    EXPECT_EQ(refused.front().message, message);
}

TEST(OwnershipPlaces, ALentBindingIsNotMoved) {
    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        // That the function owns x changes nothing: the arm does not.
        for (const std::string_view program : {
                 "fn f(x: Option<Vec<u8>>) {\n"
                 "    match x {\n        .some(a) => keep(take a)\n        .none => {}\n    }\n}\n",
                 "fn f(take x: Option<Vec<u8>>) {\n"
                 "    match x {\n        .some(a) => keep(take a)\n        .none => {}\n    }\n}\n",
             }) {
            const auto refused = refused_of_lent(program, mode);
            expect_refused(refused, "NX0211", "`a` is lent by its pattern, so it cannot be moved",
                           program);
            for (const auto& one : refused) {
                expect_same(one.help, "`match take` gives the arm the value itself");
            }
        }
        const auto field = refused_of_lent(
            "fn f(take x: Option<Pair>) {\n"
            "    match x {\n        .some(a) => keep(take a.first)\n        .none => {}\n    }\n}\n",
            mode);
        expect_refused(field, "NX0210", kField, "a field");
        // A whole value that is borrowed of it is no more its own.
        const auto whole = refused_of_lent(
            "fn f(take x: Option<Search>) {\n    match x {\n"
            "        .some(a) => match a { s => keep(take s) }\n        .none => {}\n    }\n}\n",
            mode);
        expect_refused(whole, "NX0211", kBorrowed, "a whole value");
        EXPECT_TRUE(refused_of_lent("fn f(x: Option<Vec<u8>>) {\n    match x {\n"
                                    "        .some(a) => peek(a)\n        .none => {}\n    }\n}\n",
                                    mode)
                        .empty());
    }
}

}  // namespace
