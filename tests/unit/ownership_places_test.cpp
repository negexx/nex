// What may not be moved (NX0210 and NX0211): a part of a value, and what the function does not own
// (reference, Implicit transfer sites, Partial moves, and Bounds-checked indexing and get; ADR
// 0017). And what may not hold a view or a view holder in a body (NX0208; reference, View holders
// stay local; ADR 0019). Each expected code, place and text is written from them by hand.
#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/modes.hpp"
#include "analysis/ownership/moves.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis_fixture.hpp"
#include "flow_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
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
#include <vector>

namespace {

namespace flow = nex::analysis::flow;
namespace ownership = nex::analysis::ownership;

using flow_fixture::Draft;

// On lines of their own before each program.
constexpr std::string_view kHelpers{
    "import std.fs.{File, IoError}\n"
    "struct Pair { first: Buffer<u8>, second: Buffer<u8> }\n"
    "struct Holder { result: Result<File, IoError> }\n"
    "enum Failure { because(Buffer<u8>), unknown }\n"
    "struct Outcome { result: Result<Buffer<u8>, Failure> }\n"
    "enum Search { found(Buffer<u8>), at(usize), none }\n"
    "enum Two { both(Buffer<u8>, Buffer<u8>), none }\n"
    "fn keep<T>(take value: T) { }\n"
    "fn peek(packet: Buffer<u8>) { }\n"
    "fn make_pair() -> Pair => make_pair()\n"
    "fn search() -> Search => search()\n"
    "fn two() -> Two => two()\n"
    "fn attempt() -> Buffer<u8> throws(Failure) { return attempt()? }\n"
    "struct Parts { head: View<u8> }\n"
    "fn see(views: View<View<u8>>) { }\n"};

constexpr std::string_view kElement{"an element cannot be moved out of its array or buffer"};
constexpr std::string_view kField{"a field cannot be moved out of its value"};
constexpr std::string_view kPattern{"a pattern cannot move out a payload that is not `Copy`"};
constexpr std::string_view kPayload{
    "a payload cannot be moved out of a value that is only borrowed here"};
constexpr std::string_view kViewArray{"an array cannot hold views unless it is static data"};
constexpr std::string_view kHolder{
    "a view holder is bound only from its struct literal, and is not moved, passed or stored"};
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

// ----- Parts of a value -----

TEST(OwnershipPlaces, AnElementIsNotMovedOutWhateverOwnsTheRoot) {
    expect_rejected({
        {.text = "fn f(take files: Buffer<File>) {\n    let g = files[0]\n}\n",
         .found = borrowed(2, "files[0]", kElement)},
        {.text = "fn f(files: Buffer<File>) {\n    let g = files[0]\n}\n",
         .found = borrowed(2, "files[0]", kElement)},
        {.text = "fn f(edit files: Buffer<File>) {\n    keep(files[0])\n}\n",
         .found = borrowed(2, "files[0]", kElement)},
        {.text = "fn f(take pairs: [Buffer<u8>; 2]) -> Buffer<u8> {\n    return pairs[1]\n}\n",
         .found = borrowed(2, "pairs[1]", kElement)},
    });
}

TEST(OwnershipPlaces, AFieldIsNotMovedOutWhateverOwnsTheRoot) {
    expect_rejected({
        {.text = "fn f(take pair: Pair) -> Buffer<u8> {\n    return pair.first\n}\n",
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
        {.text = "fn f(take pairs: Buffer<Pair>) {\n    let first = pairs[0].first\n}\n",
         .found = partial(2, "pairs[0].first", kField)},
        {.text = "struct Files { list: Buffer<File> }\n"
                 "fn f(take files: Files) {\n    let first = files.list[0]\n}\n",
         .found = borrowed(3, "files.list[0]", kElement)},
    });
}

// ----- Payloads -----

TEST(OwnershipPlaces, APatternDoesNotBindAPayloadThatIsNotCopy) {
    expect_rejected({
        {.text = "fn f(r: Result<File, IoError>) {\n"
                 "    match r {\n        .ok(file) => keep(1)\n        .err(_) => { }\n    }\n}\n",
         .found = partial(3, "file", kPattern)},
        {.text = "fn f(take s: Search) {\n"
                 "    match s {\n        .found(b) => peek(b)\n        _ => { }\n    }\n}\n",
         .found = partial(3, "b", kPattern)},
        // A temporary is owned, and its payload is still a part of it.
        {.text = "fn f() {\n"
                 "    match search() {\n        .found(b) => keep(b)\n        _ => { }\n    }\n}\n",
         .found = partial(3, "b", kPattern)},
    });
}

TEST(OwnershipPlaces, EachPayloadThatAPatternBindsIsReportedOnce) {
    EXPECT_EQ(found_in(R"(fn f() {
    match two() {
        .both(a, b) => keep(a)
        .none => { }
    }
})"),
              (Founds{partial(3, "a", kPattern), partial(3, "b", kPattern)}));
    EXPECT_EQ(found_in(R"(fn f(take t: Two) {
    match t {
        .both(a, b) => { }
        .none => { }
    }
    keep(t)
})"),
              (Founds{partial(3, "a", kPattern), partial(3, "b", kPattern)}));
}

TEST(OwnershipPlaces, AQuestionOrACatchDoesNotTakeAPayloadThroughALoan) {
    expect_rejected({
        {.text = "fn f(take holder: Holder) throws(IoError) {\n"
                 "    let file = holder.result?\n    file.close()?\n}\n",
         .found = partial(2, "holder.result?", kPayload)},
        {.text = "fn f(take list: Buffer<Result<File, IoError>>) throws(IoError) {\n"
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
        {.text = "fn f(edit packet: Buffer<u8>) {\n    keep(packet)\n}\n",
         .found = borrowed(2, "packet", lent("packet"))},
        {.text = "fn f(packet: Buffer<u8>) -> Buffer<u8> {\n    return packet\n}\n",
         .found = borrowed(2, "packet", lent("packet"))},
        {.text = "fn f(read packet: Buffer<u8>) {\n    let p = packet\n}\n",
         .found = borrowed(2, "packet", lent("packet"))},
        {.text = "fn f(edit w: ViewMut<u8>) -> ViewMut<u8> {\n    return w\n}\n",
         .found = borrowed(2, "w", lent("w"))},
        {.text = "fn f(edit w: ViewMut<u8>) {\n    let w2: ViewMut<u8> = w\n}\n",
         .found = borrowed(2, "w", lent("w"))},
        {.text = "fn f<T>(value: T) {\n    keep(value)\n}\n",
         .found = borrowed(2, "value", lent("value"))},
        {.text =
             "struct Box { item: Buffer<u8>\n    fn copy() -> Box {\n        return self\n    }\n"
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
        {.text = "fn f(take r: Search) {\n    match r {\n        s => keep(s)\n    }\n}\n",
         .found = partial(3, "s", kBorrowed)},
        {.text = "fn f(r: Search) {\n    match r {\n        s => keep(s)\n    }\n}\n",
         .found = borrowed(3, "s", kBorrowed)},
        {.text = "fn f(edit r: Search) {\n    match r {\n        s => keep(s)\n    }\n}\n",
         .found = borrowed(3, "s", kBorrowed)},
        {.text = "fn f() {\n    let r = search()\n    match r {\n        s => keep(s)\n    }\n}\n",
         .found = partial(4, "s", kBorrowed)},
        {.text = "fn f(take list: Buffer<Search>) {\n    match list[0] {\n        g => keep(g)\n"
                 "    }\n}\n",
         .found = borrowed(3, "g", kBorrowed)},
        {.text = "struct Held { search: Search }\n"
                 "fn f(held: Held) {\n    match held.search {\n        b => keep(b)\n    }\n}\n",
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
                                     .place = {.root = inner, .projections = {}},
                                     .pattern = true});
        draft.end(entry, flow::ReturnTerminator{});
        const nex::names::Resolution resolution{};
        const ownership::detail::Findings findings =
            ownership::detail::check_moves(draft.graph(), resolution, nex::kDefaultMaxDiagnostics);
        ASSERT_EQ(findings.kept.size(), 1U);
        EXPECT_EQ(findings.kept.front().code.text(), code);
        EXPECT_EQ(findings.kept.front().message, kBorrowed);
    }
}

// ----- What may be moved -----

TEST(OwnershipPlaces, WhatTheFunctionOwnsIsMoved) {
    expect_clean({
        "fn f() {\n    match search() {\n        s => keep(s)\n    }\n}\n",
        R"(fn f(take a: Search, take b: Search, k: Option<u8>) {
    match match k { .some(_) => a, .none => b } {
        v => keep(v)
    }
}
)",
        R"(fn f(take r: Result<File, IoError>) throws(IoError) {
    let file = r?
    file.close()?
}
)",
        "fn f() -> Buffer<u8> throws(Failure) {\n    return attempt()?\n}\n",
        "fn f(take r: Result<File, IoError>, take x: File) {\n    let file = r catch x\n}\n",
        R"(fn f(take r: Result<Buffer<u8>, Failure>, take x: Buffer<u8>) {
    let b = r catch |e| {
        keep(e)
        return
    }
}
)",
        R"(struct Box { item: Buffer<u8>
    take fn same() -> Box {
        return self
    }
}
)",
        R"(fn f(edit packet: Buffer<u8>) -> ViewMut<u8> {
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
        "fn f(take r: Search) {\n    match r {\n        _ => { }\n    }\n    keep(r)\n}\n",
        R"(fn f(pair: Pair, list: Buffer<Pair>) {
    peek(pair.first)
    peek(list[0].second)
}
)",
        "fn f(list: Buffer<u8>, n: usize) -> u8 {\n    let m = n\n    return list[m]\n}\n",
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
        {.text = "fn f(v: View<u8>) {\n    let p = Parts { head: v }\n    _ = [p]\n}\n",
         .found = held(3, "[p]", kViewArray)},
    });
}

TEST(OwnershipPlaces, AnArrayOfViewsThatIsStaticDataOrOfNoViewIsAccepted) {
    expect_clean({
        "fn f() -> usize {\n    let names: View<str> = [\"a\", \"b\"]\n    return names.len\n}\n",
        "fn f(n: u8) -> usize {\n    let bytes = [n, 2]\n    return bytes.len\n}\n",
    });
}

// ----- View holders -----

TEST(OwnershipPlaces, AViewHolderIsNotStoredInAnotherValue) {
    expect_rejected({
        {.text = "fn f(v: View<u8>) {\n    _ = Option.some(Parts { head: v })\n}\n",
         .found = held(2, "Parts { head: v }", kHolder)},
        {.text = "fn f(v: View<u8>) {\n    let o: Option<Parts> = .some(Parts { head: v })\n}\n",
         .found = held(2, "Parts { head: v }", kHolder)},
        {.text = "fn f(v: View<u8>) {\n    let list = [Parts { head: v }]\n}\n",
         .found = held(2, "[Parts { head: v }]", kViewArray)},
    });
    // An Option of a holder with no holder in it.
    expect_clean({"fn f() {\n    let o: Option<Parts> = .none\n}\n"});
}

TEST(OwnershipPlaces, AViewHolderIsNotAssignedMovedOrPassed) {
    expect_rejected({
        {.text = "fn f(v: View<u8>) {\n    var p = Parts { head: v }\n"
                 "    p = Parts { head: v }\n}\n",
         .found = held(3, "p = Parts { head: v }", kHolder)},
        {.text = "fn f(v: View<u8>) {\n    let p = Parts { head: v }\n"
                 "    var r = Parts { head: v }\n    r = p\n}\n",
         .found = held(4, "r = p", kHolder)},
        {.text = "fn f(v: View<u8>) {\n    let p = Parts { head: v }\n    let q = p\n}\n",
         .found = held(3, "p", kHolder)},
    });
}

// A graph that passes a made struct of the type to a call is refused for it.
void expect_argument_refused(const analysis_fixture::Typed& typed, flow::detail::Modes& modes,
                             nex::analysis::TypeRef type, flow::ArgumentMode mode) {
    Draft draft;
    const flow::TempId made = draft.add_temp(type, true);
    const flow::BlockId entry = draft.add_block();
    draft.emit(entry, flow::Aggregate{.result = made,
                                      .kind = flow::AggregateKind::structure,
                                      .name = {},
                                      .parts = {}});
    draft.emit(entry, flow::CallInstr{.callee = {.kind = flow::CalleeKind::builtin_function,
                                                 .owner = {},
                                                 .name = "keep"},
                                      .arguments = {{.value = made, .mode = mode}}});
    draft.end(entry, flow::ReturnTerminator{});
    const ownership::detail::Findings findings = ownership::detail::check_moves(
        draft.graph(), typed.checked.resolution, nex::kDefaultMaxDiagnostics,
        ownership::detail::ViewTypes{typed.analysis.types, modes});
    ASSERT_EQ(findings.kept.size(), 1U);
    EXPECT_EQ(findings.kept.front().code.text(), "NX0208");
    EXPECT_EQ(findings.kept.front().message, kHolder);
}

// No source reaches this: a parameter that holds a view is refused at its header, `print` takes no
// struct and no type argument holds a view.
TEST(OwnershipPlaces, AViewHolderIsNotAnArgument) {
    const analysis_fixture::Typed typed = analysis_fixture::type_check(
        {{.path = "main", .text = "struct Parts { head: View<u8> }\n"}});
    ASSERT_EQ(typed.analysis.view_holders.size(), 1U);
    const std::optional<nex::analysis::TypeRef> parts =
        typed.analysis.declared[typed.analysis.view_holders.begin()->index];
    ASSERT_TRUE(parts.has_value());
    flow::detail::Modes modes{typed.checked.map, typed.checked.package, typed.checked.resolution,
                              typed.analysis};
    for (const flow::ArgumentMode mode : {flow::ArgumentMode::read, flow::ArgumentMode::take}) {
        expect_argument_refused(typed, modes, *parts, mode);
    }
}

TEST(OwnershipPlaces, AViewHolderIsBoundOnlyFromItsStructLiteral) {
    expect_rejected({
        {.text = "fn f(v: View<u8>, s: Search) {\n    let p = match s {\n"
                 "        .none => Parts { head: v }\n        _ => Parts { head: v }\n"
                 "    }\n}\n",
         .found = held(2,
                       "match s {\n        .none => Parts { head: v }\n"
                       "        _ => Parts { head: v }\n    }",
                       kHolder)},
        {.text = "fn f(v: View<u8>) {\n"
                 "    let r: Result<Parts, Failure> = .err(.unknown)\n"
                 "    let p = r catch Parts { head: v }\n}\n",
         .found = held(3, "r catch Parts { head: v }", kHolder)},
        {.text = "fn f(v: View<u8>, s: Search) -> usize {\n    let p = Parts { head: v }\n"
                 "    return (match s {\n        .none => p\n"
                 "        _ => Parts { head: v }\n    }).head.len\n}\n",
         .found = held(4, "p", kHolder)},
    });
    // A pattern reaches a holder only as a payload, which it does not move out: that comes first.
    expect_rejected({
        {.text = "fn f() {\n    let o: Option<Parts> = .none\n    match o {\n"
                 "        .some(q) => { }\n        .none => { }\n    }\n}\n",
         .found = partial(4, "q", kPattern)},
    });
}

TEST(OwnershipPlaces, AViewHolderIsReadAndDiscardedInPlace) {
    expect_clean({
        "fn f(v: View<u8>) -> usize {\n    let p = Parts { head: v }\n    _ = p\n"
        "    return p.head.len\n}\n",
        "fn f(v: View<u8>) -> usize {\n    return Parts { head: v }.head.len\n}\n",
        "fn f(v: View<u8>) -> usize {\n    let head = Parts { head: v }.head\n"
        "    _ = Parts { head: v }\n    return head.len\n}\n",
        "fn f(v: View<u8>, s: Search) -> usize {\n    return (match s {\n"
        "        .none => Parts { head: v }\n        _ => Parts { head: v }\n"
        "    }).head.len\n}\n",
    });
}

TEST(OwnershipPlaces, ARefusedUseOfAViewHolderMovesNothing) {
    EXPECT_EQ(found_in(R"(fn f(v: View<u8>) -> usize {
    let p = Parts { head: v }
    let q = p
    let r = p
    return p.head.len
})"),
              (Founds{held(3, "p", kHolder), held(4, "p", kHolder)}));
}

TEST(OwnershipPlaces, AViewHolderInCodeThatIsNotReachedIsSilent) {
    expect_clean({"fn f(v: View<u8>) {\n    return\n    let p = Parts { head: v }\n"
                  "    let q = p\n    let list = [v]\n}\n"});
}

// An assignment to a `let` is also refused as no mutable place, which this comes before. The limit
// is reached before the assignment, which counts once all the same.
TEST(OwnershipPlaces, AHeldViewComesBeforeWhatIsNotMutableAndCountsOnce) {
    constexpr std::string_view kProgram{R"(fn f(v: View<u8>, pair: Pair) {
    let p = Parts { head: v }
    keep(pair.first)
    keep(pair.second)
    p = Parts { head: v }
})"};
    const Founds all{partial(3, "pair.first", kField), partial(4, "pair.second", kField),
                     held(5, "p = Parts { head: v }", kHolder)};
    EXPECT_EQ(found_in(kProgram), all);
    EXPECT_EQ(found_in(kProgram, 1), (Founds{all[0],
                                             {.line = 4,
                                              .at = "pair.second",
                                              .code = "NX0105",
                                              .message = "2 further errors were not reported"}}));
}

// ----- With what is used after it was moved -----

TEST(OwnershipPlaces, ARejectedMoveMovesNothing) {
    EXPECT_EQ(found_in(R"(fn f(edit packet: Buffer<u8>) {
    keep(packet)
    peek(packet)
})"),
              (Founds{borrowed(2, "packet", lent("packet"))}));
    EXPECT_EQ(found_in(R"(fn f(take pair: Pair, n: usize) {
    for _ in 0..n {
        let first = pair.first
    }
    keep(pair)
})"),
              (Founds{partial(3, "pair.first", kField)}));
}

TEST(OwnershipPlaces, ARejectedMoveIsAUse) {
    EXPECT_EQ(found_in(R"(fn f(take pair: Pair) {
    keep(pair)
    let first = pair.first
})"),
              (Founds{used(3, "pair.first", "pair"), partial(3, "pair.first", kField)}));
}

TEST(OwnershipPlaces, CodeThatIsNotReachedIsSilent) {
    expect_clean({"fn f(packet: Buffer<u8>, pair: Pair) {\n    return\n    keep(packet)\n"
                  "    keep(pair.first)\n}\n"});
}

TEST(OwnershipPlaces, TheLimitCountsBothKindsInSourceOrder) {
    constexpr std::string_view kProgram{R"(fn f(take a: Buffer<u8>, pair: Pair) {
    keep(pair.first)
    keep(a)
    keep(a)
    keep(pair.second)
    keep(pair)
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
    constexpr std::string_view kMoveFirst{R"(fn f(take a: Buffer<u8>) {
    let n: usize = 0
    keep(a)
    keep(a)
    n = 1
})"};
    const Founds move_first{used(4, "a", "a"), immutable(5, "n = 1", "n")};
    EXPECT_EQ(found_in(kMoveFirst), move_first);
    EXPECT_EQ(found_in(kMoveFirst, 1), (Founds{move_first[0], left_out(5, "n = 1")}));

    constexpr std::string_view kMoveLast{R"(fn f(take a: Buffer<u8>) {
    let n: usize = 0
    n = 1
    keep(a)
    keep(a)
})"};
    EXPECT_EQ(found_in(kMoveLast, 1), (Founds{immutable(3, "n = 1", "n"), left_out(5, "a")}));
}

// One access has one diagnostic: what is not mutable comes before a use of what was moved.
TEST(OwnershipPlaces, AnAccessThatBothRefuseIsReportedAsNotMutable) {
    constexpr std::string_view kOne{R"(fn reset(edit b: Buffer<u8>) { }
fn f(take b: Buffer<u8>) {
    let a = b
    keep(a)
    reset(a)
})"};
    EXPECT_EQ(found_in(kOne), (Founds{immutable(5, "a", "a")}));
    // The dropped one is not counted, whether or not the limit has room for it.
    constexpr std::string_view kPast{R"(fn reset(edit b: Buffer<u8>) { }
fn f(take b: Buffer<u8>) {
    let n: usize = 0
    n = 1
    let a = b
    keep(a)
    reset(a)
})"};
    EXPECT_EQ(found_in(kPast, 1), (Founds{immutable(4, "n = 1", "n"), left_out(7, "a")}));
    EXPECT_EQ(found_in(kPast), (Founds{immutable(4, "n = 1", "n"), immutable(7, "a", "a")}));
}

// With an access that is not mutable too, a value past the limit counts once, as its reports are
// not worked out.
TEST(OwnershipPlaces, TheNoteCountsAValuePastTheLimitOnceBesideAMutation) {
    constexpr std::string_view kProgram{
        R"(fn f(take a: Buffer<u8>, take b: Buffer<u8>, take c: Buffer<u8>, take d: Buffer<u8>) {
    let n: usize = 0
    keep(a)
    keep(a)
    keep(b)
    keep(b)
    keep(c)
    keep(c)
    c = d
    keep(c)
    keep(c)
    n = 1
})"};
    EXPECT_EQ(found_in(kProgram, 1), (Founds{used(4, "a", "a"),
                                             {.line = 6,
                                              .at = "b",
                                              .code = "NX0105",
                                              .message = "3 further errors were not reported"}}));
}

}  // namespace
