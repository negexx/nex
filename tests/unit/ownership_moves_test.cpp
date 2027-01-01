// Use after move (NX0203): the examples of the reference from "Copy types" to "Take arguments of
// failing calls", what the plan of slice 8 adds, and graphs that no source text lowers to. Each
// expected line and text is written from the reference by hand.
#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/moves.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis_fixture.hpp"
#include "flow_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ostream>
#include <print>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace flow = nex::analysis::flow;
namespace ownership = nex::analysis::ownership;

using flow_fixture::Draft;

// The helpers of the reference, on lines of their own before each program.
constexpr std::string_view kHelpers{"import std.fs.{File, IoError}\n"
                                    "enum DecodeError { missing_length, truncated }\n"
                                    "struct Pair { first: Vec<u8>, second: Vec<u8> }\n"
                                    "fn consume(take packet: Vec<u8>) { }\n"
                                    "fn peek(packet: Vec<u8>) { }\n"
                                    "fn touch(file: File) { }\n"
                                    "fn fill(edit dst: ViewMut<u8>) { }\n"
                                    "fn both(take a: Vec<u8>, b: Vec<u8>) { }\n"
                                    "fn sized(n: usize, take a: Vec<u8>) { }\n"
                                    "fn take_view(take a: Vec<u8>, b: View<u8>) { }\n"
                                    "fn pair(take a: u32, b: u32) { }\n"
                                    "fn append(edit dst: Vec<u8>, src: Vec<u8>) { }\n"
                                    "fn exchange(edit a: Vec<u8>, edit b: Vec<u8>) { }\n"
                                    "fn resize(edit packet: Vec<u8>, n: usize) { }\n"
                                    "fn fresh() -> Vec<u8> => fresh()\n"
                                    "fn accepts(take packet: Vec<u8>) -> bool => true\n"
                                    "fn first_of(take pair: Pair) -> Vec<u8> => first_of(take pair)\n"};

// One diagnostic: its line in the program after the helpers, its message, and the place that
// explains it. The note about what was not reported has no such place, and so line 0.
struct Found {
    std::int64_t line{};
    std::string message;
    std::int64_t moved_line{};
    std::string moved;

    friend bool operator==(const Found&, const Found&) = default;

    friend std::ostream& operator<<(std::ostream& out, const Found& found) {
        std::print(out, R"({{{}, "{}", {}, "{}"}})", found.line, found.message, found.moved_line,
                   found.moved);
        return out;
    }
};

using Founds = std::vector<Found>;

// The line of a span in the program after the helpers.
[[nodiscard]] std::int64_t line_of(const analysis_fixture::Typed& typed, nex::Span span) {
    const auto at = typed.checked.map.locate(span.file, span.begin);
    return static_cast<std::int64_t>(at.value_or(nex::LineColumn{}).line) -
           std::ranges::count(kHelpers, '\n');
}

// Fails the test for each error of the program, and says whether there was any.
[[nodiscard]] bool has_other_errors(const analysis_fixture::Typed& typed,
                                    std::string_view program) {
    if (typed.checked.resolution.diagnostics.empty() && typed.analysis.diagnostics.empty()) {
        return false;
    }
    for (const nex::Diagnostic& diagnostic : typed.analysis.diagnostics) {
        ADD_FAILURE() << diagnostic.code.text() << ": " << diagnostic.message << "\n" << program;
    }
    return true;
}

[[nodiscard]] Found found_of(const analysis_fixture::Typed& typed,
                             const nex::Diagnostic& diagnostic) {
    Found found{.line = line_of(typed, std::get<nex::Span>(diagnostic.primary)),
                .message = diagnostic.message,
                .moved = {}};
    if (diagnostic.severity == nex::Severity::note) {
        EXPECT_EQ(diagnostic.code.text(), "NX0105");
        return found;
    }
    EXPECT_EQ(diagnostic.code.text(), "NX0203");
    EXPECT_EQ(diagnostic.severity, nex::Severity::error);
    EXPECT_EQ(diagnostic.related.size(), 1U);
    if (!diagnostic.related.empty()) {
        found.moved_line = line_of(typed, diagnostic.related.front().span);
        found.moved = diagnostic.related.front().message;
    }
    return found;
}

// What the checker says of the program, which must have no other error. Every error is an NX0203
// with one related location, and only a note, the last of the list, is anything else.
[[nodiscard]] Founds found_in(std::string_view program,
                              std::size_t limit = nex::kDefaultMaxDiagnostics) {
    const analysis_fixture::Typed typed = analysis_fixture::type_check(
        {{.path = "main", .text = std::format("{}{}", kHelpers, program)}});
    if (has_other_errors(typed, program)) {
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
        founds.push_back(found_of(typed, diagnostic));
    }
    return founds;
}

struct Program {
    std::string_view name;
    std::string_view text;
};

struct Rejected {
    std::string_view name;
    std::string_view text;
    Found found;
};

// ----- The reference -----

TEST(OwnershipMoves, TheAcceptedExamplesOfTheReferenceAreClean) {
    const std::vector<Program> programs{
        {.name = "Copy types", .text = R"(fn total(input: View<u8>, n: usize) -> usize {
    let again = input
    let m = n
    return again.len + input.len + m
})"},
        {.name = "Implicit transfer sites, pass_on", .text = R"(fn pass_on(take packet: Vec<u8>) {
    let moved = packet
    consume(take moved)
})"},
        {.name = "Implicit transfer sites, sizes", .text = R"(fn sizes(take packet: Vec<u8>) {
    sized(packet.len, take packet)
})"},
        {.name = "Implicit transfer sites, unwrap",
         .text = R"(fn unwrap(take r: Result<File, IoError>) throws(IoError) {
    let file = r?
    file.close()?
})"},
        {.name = "Implicit transfer sites, choose",
         .text = R"(fn choose(take a: File, take b: File, flag: Option<u8>) -> File {
    return match flag {
        .some(_) => a,
        .none    => b,
    }
})"},
        {.name = "Use after move",
         .text = R"(fn restart(take first: Vec<u8>, take second: Vec<u8>) {
    var current = first
    consume(take current)
    current = second
    peek(current)
})"},
        {.name = "Moves across branches, route",
         .text = R"(fn route(take packet: Vec<u8>, flag: bool) {
    if flag {
        consume(take packet)
        return
    }
    peek(packet)
})"},
        {.name = "Moves across branches, swap_in",
         .text = R"(fn swap_in(take packet: Vec<u8>, take other: Vec<u8>, flag: bool) {
    var current = packet
    if flag {
        consume(take current)
        current = other
    }
    peek(current)
})"},
        {.name = "Moves in loops, reopen", .text = R"(fn reopen(n: usize) throws(IoError) {
    var file = File.open("a.bin")?
    for _ in 0..n {
        file.close()?
        file = File.open("a.bin")?
    }
    file.close()?
})"},
        {.name = "Moves in loops, each", .text = R"(fn each(n: usize) throws(IoError) {
    for _ in 0..n {
        let file = File.open("a.bin")?
        file.close()?
    }
})"},
        {.name = "Moves in loops, first_only",
         .text = R"(fn first_only(take packet: Vec<u8>, n: usize) {
    for _ in 0..n {
        consume(take packet)
        return
    }
    peek(packet)
})"},
        {.name = "Edit exclusivity", .text = R"(fn use_pair(n: u32) {
    pair(n, n)
}
fn merge(edit first: Vec<u8>, edit second: Vec<u8>) {
    append(first, second)
    exchange(first, second)
    resize(first, first.len)
}
fn read_after_last_use(edit packet: Vec<u8>) {
    let w: ViewMut<u8> = packet
    w[0] = 1
    peek(packet)
})"},
        {.name = "Consuming methods and close", .text = R"(fn run() throws(IoError) {
    let file = File.open("records.bin")?
    touch(file)
    file.close()?
})"},
        {.name = "Take arguments of failing calls",
         .text = R"(fn store(edit files: Vec<File>, take file: File) throws(AllocError) {
    files.push(take file)?
})"},
    };
    for (const auto& [name, text] : programs) {
        EXPECT_EQ(found_in(text), Founds{}) << name;
    }
}

TEST(OwnershipMoves, AValueMovedOnlyInALeavingArmStaysUsable) {
    const std::vector<Program> programs{
        {.name = "return", .text = R"(fn f(take a: Vec<u8>, o: Option<u8>) {
    let n = match o {
        .some(v) => v,
        .none => { consume(take a)
            return },
    }
    peek(a)
})"},
        {.name = "throw", .text = R"(fn f(take a: Vec<u8>, o: Option<u8>) throws(DecodeError) {
    let n = match o {
        .some(v) => v,
        .none => { consume(take a)
            throw DecodeError.truncated },
    }
    peek(a)
})"},
        {.name = "a dead arm inside", .text = R"(fn f(take a: Vec<u8>, o: Option<u8>) {
    let n = match o {
        .some(v) => v,
        .none => { consume(take a)
            match o {
                _ => { return },
                .none => {},
            } },
    }
    peek(a)
})"},
    };
    for (const auto& [name, text] : programs) {
        EXPECT_EQ(found_in(text), Founds{}) << name;
    }
}

TEST(OwnershipMoves, TheRejectedExamplesOfTheReferenceAreReported) {
    const std::vector<Rejected> programs{
        {.name = "Copy types",
         .text = R"(fn dup(take packet: Vec<u8>) {
    let copy = packet
    peek(packet)
})",
         .found = {.line = 3,
                   .message = "`packet` is used after it was moved",
                   .moved_line = 2,
                   .moved = "moved here, into `copy`"}},
        {.name = "Implicit transfer sites, twice",
         .text = R"(fn twice(take packet: Vec<u8>) {
    both(take packet, packet)
})",
         .found = {.line = 2,
                   .message = "`packet` is used after it was moved",
                   .moved_line = 2,
                   .moved = "moved here: the parameter of `both` is `take`"}},
        {.name = "Implicit transfer sites, unwrap_twice",
         .text = R"(fn unwrap_twice(take r: Result<File, IoError>) throws(IoError) {
    let a = r?
    let b = r?
    a.close()?
    b.close()?
})",
         .found = {.line = 3,
                   .message = "`r` is used after it was moved",
                   .moved_line = 2,
                   .moved = "moved here, by `?` or `catch`"}},
        {.name = "Implicit transfer sites, discard_then_unwrap",
         .text = R"(fn discard_then_unwrap(take r: Result<File, IoError>) throws(IoError) {
    _ = r
    let file = r?
    file.close()?
})",
         .found = {.line = 3,
                   .message = "`r` is used after it was moved",
                   .moved_line = 2,
                   .moved = "moved here, by `_ =`"}},
        {.name = "Implicit transfer sites, example",
         .text = R"(fn example(take file: File, flag: Option<u8>) {
    _ = match flag {
        .some(_) => file,
        .none    => file,
    }
    _ = file.close()
})",
         .found = {.line = 6,
                   .message = "`file` is used after it was moved",
                   .moved_line = 3,
                   .moved = "moved here, as the value of this branch"}},
        {.name = "Implicit transfer sites, reborrow",
         .text = R"(fn reborrow(edit packet: Vec<u8>) {
    let w: ViewMut<u8> = packet
    fill(w)
    let w2 = w
    fill(w)
})",
         .found = {.line = 5,
                   .message = "`w` is used after it was moved",
                   .moved_line = 4,
                   .moved = "moved here, into `w2`"}},
        {.name = "Use after move",
         .text = R"(fn twice(take packet: Vec<u8>) {
    consume(take packet)
    peek(packet)
})",
         .found = {.line = 3,
                   .message = "`packet` is used after it was moved",
                   .moved_line = 2,
                   .moved = "moved here: the parameter of `consume` is `take`"}},
        {.name = "Moves across branches, route",
         .text = R"(fn route(take packet: Vec<u8>, flag: bool) {
    if flag {
        consume(take packet)
    }
    peek(packet)
})",
         .found = {.line = 5,
                   .message = "`packet` is used after it was moved",
                   .moved_line = 3,
                   .moved = "moved here: the parameter of `consume` is `take`"}},
        {.name = "Moves across branches, merge_arms",
         .text = R"(fn merge_arms(take a: File, take b: File, flag: Option<u8>) {
    let kept = match flag {
        .some(_) => a,
        .none    => b,
    }
    _ = a.close()
    _ = kept.close()
})",
         .found = {.line = 6,
                   .message = "`a` is used after it was moved",
                   .moved_line = 3,
                   .moved = "moved here, as the value of this branch"}},
        {.name = "Moves in loops, drain",
         .text = R"(fn drain(take packet: Vec<u8>, n: usize) {
    for _ in 0..n {
        consume(take packet)
    }
})",
         .found = {.line = 3,
                   .message = "`packet` is moved again on a later pass of the loop",
                   .moved_line = 3,
                   .moved = "moved here: the parameter of `consume` is `take`, in an earlier pass "
                            "of the loop"}},
        {.name = "Edit exclusivity, take_first",
         .text = R"(fn take_first(take packet: Vec<u8>) {
    take_view(take packet, packet)
})",
         .found = {.line = 2,
                   .message = "`packet` is used after it was moved",
                   .moved_line = 2,
                   .moved = "moved here: the parameter of `take_view` is `take`"}},
        {.name = "Consuming methods and close",
         .text = R"(fn run() throws(IoError) {
    let file = File.open("records.bin")?
    file.close()?
    touch(file)
})",
         .found = {.line = 4,
                   .message = "`file` is used after it was moved",
                   .moved_line = 3,
                   .moved = "moved here: `close` takes its receiver"}},
        {.name = "Take arguments of failing calls, store",
         .text = R"(fn store(edit files: Vec<File>, take file: File) throws(AllocError) {
    files.push(take file)?
    touch(file)
})",
         .found = {.line = 3,
                   .message = "`file` is used after it was moved",
                   .moved_line = 2,
                   .moved = "moved here: the parameter of `push` is `take`"}},
        {.name = "Take arguments of failing calls, store_match",
         .text = R"(fn store_match(edit files: Vec<File>, take file: File) {
    match files.push(take file) {
        .ok()   => { }
        .err(_) => touch(file)
    }
})",
         .found = {.line = 4,
                   .message = "`file` is used after it was moved",
                   .moved_line = 2,
                   .moved = "moved here: the parameter of `push` is `take`"}},
    };
    for (const auto& [name, text, found] : programs) {
        EXPECT_EQ(found_in(text), Founds{found}) << name;
    }
}

// ----- The other sites that move -----

// ADR 0044: an error that owns memory is moved out of the Result into the case, once. The IR
// verifier runs on the graph in found_in.
TEST(OwnershipMoves, AnErrorThatOwnsMemoryIsMovedIntoItsFromCase) {
    EXPECT_EQ(found_in(R"(enum Held { kept(Vec<u8>) }
enum Wider { held(from Held) }
fn step() -> u8 throws(Held) => step()?
fn run(take p: Vec<u8>) -> u8 throws(Wider) {
    let a = step()?
    let b = step()?
    consume(take p)
    return a + b
})"),
              Founds{});
}

TEST(OwnershipMoves, AnAssignmentAndALiteralSayWhereTheyMoved) {
    EXPECT_EQ(found_in(R"(fn f(take a: Vec<u8>, take b: Vec<u8>) {
    var slot = b
    slot = a
    peek(a)
})"),
              (Founds{{.line = 4,
                       .message = "`a` is used after it was moved",
                       .moved_line = 3,
                       .moved = "moved here, by this assignment"}}));
    EXPECT_EQ(found_in(R"(fn f(take a: Vec<u8>, take b: Vec<u8>) {
    let made = Pair { first: a, second: b }
    peek(b)
})"),
              (Founds{{.line = 3,
                       .message = "`b` is used after it was moved",
                       .moved_line = 2,
                       .moved = "moved here, into a new value"}}));
}

TEST(OwnershipMoves, TheFallbackOfACatchMovesOnThePathThatEvaluatesIt) {
    EXPECT_EQ(found_in(R"(fn f(take r: Result<File, IoError>, take spare: File) {
    let file = r catch spare
    touch(spare)
})"),
              (Founds{{.line = 3,
                       .message = "`spare` is used after it was moved",
                       .moved_line = 2,
                       .moved = "moved here, as the value of this branch"}}));
}

TEST(OwnershipMoves, TheRightOperandOfAnAndIsABranch) {
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, flag: bool) {
    if flag && accepts(take p) { }
    peek(p)
})"),
              (Founds{{.line = 3,
                       .message = "`p` is used after it was moved",
                       .moved_line = 2,
                       .moved = "moved here: the parameter of `accepts` is `take`"}}));
}

// ----- Joins and paths that nothing reaches -----

TEST(OwnershipMoves, AValueRestoredOnOneBranchOnlyIsMovedAfterTheJoin) {
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, take other: Vec<u8>, flag: bool) {
    var current = p
    consume(take current)
    if flag {
        current = other
    }
    peek(current)
})"),
              (Founds{{.line = 7,
                       .message = "`current` is used after it was moved",
                       .moved_line = 3,
                       .moved = "moved here: the parameter of `consume` is `take`"}}));
}

TEST(OwnershipMoves, CodeThatIsNotReachedIsSilent) {
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>) {
    consume(take p)
    return
    peek(p)
    consume(take p)
    consume(take p)
})"),
              Founds{});
}

TEST(OwnershipMoves, OneMoveIsReportedOnceAtItsFirstUse) {
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, flag: bool) {
    consume(take p)
    if flag {
        peek(p)
    } else {
        peek(p)
    }
    peek(p)
})"),
              (Founds{{.line = 4,
                       .message = "`p` is used after it was moved",
                       .moved_line = 2,
                       .moved = "moved here: the parameter of `consume` is `take`"}}));
}

TEST(OwnershipMoves, MovesThatShareTheirFirstUseGiveOneReport) {
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, flag: bool) {
    if flag {
        consume(take p)
    } else {
        consume(take p)
    }
    peek(p)
})"),
              (Founds{{.line = 7,
                       .message = "`p` is used after it was moved",
                       .moved_line = 3,
                       .moved = "moved here: the parameter of `consume` is `take`"}}));
}

// ----- Loops -----

TEST(OwnershipMoves, AMoveThatTheNextPassRepeatsIsReportedAtTheMove) {
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, n: usize) {
    for _ in 0..n {
        peek(p)
        consume(take p)
    }
})"),
              (Founds{{.line = 4,
                       .message = "`p` is moved again on a later pass of the loop",
                       .moved_line = 4,
                       .moved = "moved here: the parameter of `consume` is `take`, in an earlier "
                                "pass of the loop"}}));
    // The way from the use to the move passes the blocks of another loop.
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, n: usize) {
    for _ in 0..n {
        peek(p)
        for _ in 0..n { }
        consume(take p)
    }
})"),
              (Founds{{.line = 5,
                       .message = "`p` is moved again on a later pass of the loop",
                       .moved_line = 5,
                       .moved = "moved here: the parameter of `consume` is `take`, in an earlier "
                                "pass of the loop"}}));
}

// The use after the move does not hide the use before it from the move.
TEST(OwnershipMoves, AMoveBetweenTwoUsesInALoopIsReportedAtTheMove) {
    const Founds at_the_move{
        {.line = 4,
         .message = "`p` is moved again on a later pass of the loop",
         .moved_line = 4,
         .moved = "moved here: the parameter of `consume` is `take`, in an earlier pass of the "
                  "loop"}};
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, n: usize) {
    for _ in 0..n {
        peek(p)
        consume(take p)
        peek(p)
    }
})"),
              at_the_move);
    // The later use is in another block.
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, n: usize) {
    for _ in 0..n {
        peek(p)
        consume(take p)
        for _ in 0..n { }
        peek(p)
    }
})"),
              at_the_move);
}

// The only other use follows the move.
TEST(OwnershipMoves, AMoveBeforeTheOnlyOtherUseOfItsLoopIsReportedAtTheMove) {
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, n: usize) {
    for _ in 0..n {
        consume(take p)
        peek(p)
    }
})"),
              (Founds{{.line = 3,
                       .message = "`p` is moved again on a later pass of the loop",
                       .moved_line = 3,
                       .moved = "moved here: the parameter of `consume` is `take`, in an earlier "
                                "pass of the loop"}}));
}

TEST(OwnershipMoves, TwoMovesInALoopGiveOneReportAtTheSecond) {
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, n: usize) {
    for _ in 0..n {
        consume(take p)
        consume(take p)
    }
})"),
              (Founds{{.line = 4,
                       .message = "`p` is used after it was moved",
                       .moved_line = 3,
                       .moved = "moved here: the parameter of `consume` is `take`"}}));
}

// The move does not repeat with the value gone: each pass restores it before the move.
TEST(OwnershipMoves, AUseBeforeTheRestoringWriteOfTheNextPassIsReportedAtTheUse) {
    EXPECT_EQ(found_in(R"(fn f(n: usize) {
    var p = fresh()
    for _ in 0..n {
        peek(p)
        p = fresh()
        consume(take p)
    }
})"),
              (Founds{{.line = 4,
                       .message = "`p` is used after it was moved",
                       .moved_line = 6,
                       .moved = "moved here: the parameter of `consume` is `take`"}}));
}

TEST(OwnershipMoves, AMoveInALoopIsAlsoSeenAfterTheLoop) {
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>, n: usize) {
    for i in 0..n {
        if i == 3 {
            p = fresh()
        }
    }
    for _ in 0..n {
        consume(take p)
        p = fresh()
    }
    peek(p)
    for _ in 0..n {
        p = fresh()
        consume(take p)
    }
    peek(p)
})"),
              (Founds{{.line = 16,
                       .message = "`p` is used after it was moved",
                       .moved_line = 14,
                       .moved = "moved here: the parameter of `consume` is `take`"}}));
}

// The place that is written stands before the value in the source, and after it in time.
TEST(OwnershipMoves, AFieldOfAMovedValueIsNotWritten) {
    EXPECT_EQ(found_in(R"(fn f(take given: Pair) {
    var holder = given
    holder.first = first_of(take holder)
})"),
              (Founds{{.line = 3,
                       .message = "`holder` is used after it was moved",
                       .moved_line = 3,
                       .moved = "moved here: the parameter of `first_of` is `take`"}}));
    EXPECT_EQ(found_in(R"(fn f(take given: Pair) {
    var holder = given
    holder = Pair { first: first_of(take holder), second: fresh() }
    peek(holder.first)
})"),
              Founds{});
}

// ----- Generics and signatures -----

TEST(OwnershipMoves, AValueOfATypeParameterMoves) {
    EXPECT_EQ(found_in(R"(fn keep<T>(take value: T) { }
fn f<T>(take value: T) {
    keep(take value)
    keep(take value)
}
fn g<T: Copy>(take value: T) {
    keep(take value)
    keep(take value)
})"),
              (Founds{{.line = 4,
                       .message = "`value` is used after it was moved",
                       .moved_line = 3,
                       .moved = "moved here: the parameter of `keep` is `take`"}}));
}

TEST(OwnershipMoves, TheBodyOfACalleeChangesNothingForItsCaller) {
    constexpr std::string_view kCaller{R"(fn caller(take p: Vec<u8>) {
    let got = callee(take p)
    peek(p)
}
)"};
    const Founds expected{{.line = 3,
                           .message = "`p` is used after it was moved",
                           .moved_line = 2,
                           .moved = "moved here: the parameter of `callee` is `take`"}};
    EXPECT_EQ(
        found_in(std::format("{}fn callee(take p: Vec<u8>) -> Vec<u8> {{ return p }}\n", kCaller)),
        expected);
    EXPECT_EQ(found_in(std::format("{}fn callee(take p: Vec<u8>) -> Vec<u8> {{ return fresh() }}\n",
                                   kCaller)),
              expected);
}

TEST(OwnershipMoves, AViewPassedThroughAPropagationIsClean) {
    EXPECT_EQ(found_in(R"(fn payload(input: View<u8>) -> View<u8> throws(DecodeError) {
    return input
}
fn f(input: View<u8>) -> View<u8> throws(DecodeError) {
    let body = input[1..]
    return payload(body)?
})"),
              Founds{});
}

// ----- Many values and the limit -----

// More values than one pass of the analysis takes, so that none is taken for another.
TEST(OwnershipMoves, ManyValuesAreToldApart) {
    constexpr std::int64_t kValues = 200;
    std::string parameters{"flag: bool"};
    std::string moves;
    std::string uses;
    Founds expected;
    for (std::int64_t at = 0; at < kValues; ++at) {
        parameters += std::format(", take p{}: Vec<u8>", at);
        moves += std::format("    if flag {{ consume(p{}) }}\n", at);
        if (at % 3 == 0) {
            uses += std::format("    peek(p{})\n", at);
            expected.push_back({.line = 2 + kValues + static_cast<std::int64_t>(expected.size()),
                                .message = std::format("`p{}` is used after it was moved", at),
                                .moved_line = 2 + at,
                                .moved = "moved here: the parameter of `consume` is `take`"});
        }
    }
    EXPECT_EQ(found_in(std::format("fn f({}) {{\n{}{}}}\n", parameters, moves, uses)), expected);
}

constexpr std::string_view kThreeBad{R"(fn f(take a: Vec<u8>, take b: Vec<u8>) {
    consume(take b)
    consume(take a)
    peek(a)
    peek(b)
}
fn g(take c: Vec<u8>) {
    consume(take c)
    peek(c)
})"};

TEST(OwnershipMoves, TheLimitKeepsTheFirstErrorsAndCountsTheRest) {
    const Found a{.line = 4,
                  .message = "`a` is used after it was moved",
                  .moved_line = 3,
                  .moved = "moved here: the parameter of `consume` is `take`"};
    const Found b{.line = 5,
                  .message = "`b` is used after it was moved",
                  .moved_line = 2,
                  .moved = "moved here: the parameter of `consume` is `take`"};
    const Found c{.line = 9,
                  .message = "`c` is used after it was moved",
                  .moved_line = 8,
                  .moved = "moved here: the parameter of `consume` is `take`"};
    EXPECT_EQ(
        found_in(kThreeBad, 1),
        (Founds{a, {.line = 5, .message = "2 further errors were not reported", .moved = {}}}));
    // The limit is reached at the end of f, which leaves none for g.
    EXPECT_EQ(
        found_in(kThreeBad, 2),
        (Founds{a, b, {.line = 9, .message = "1 further error was not reported", .moved = {}}}));
    EXPECT_EQ(found_in(kThreeBad, 3), (Founds{a, b, c}));
    EXPECT_EQ(found_in(kThreeBad, nex::kNoDiagnosticLimit), (Founds{a, b, c}));
}

TEST(OwnershipMoves, TheLimitHoldsForTheErrorsOfOneValueToo) {
    EXPECT_EQ(found_in(R"(fn f(take p: Vec<u8>) {
    consume(take p)
    consume(take p)
    consume(take p)
})",
                       1),
              (Founds{{.line = 3,
                       .message = "`p` is used after it was moved",
                       .moved_line = 2,
                       .moved = "moved here: the parameter of `consume` is `take`"},
                      {.line = 4, .message = "1 further error was not reported", .moved = {}}}));
}

// ----- Graphs written by hand -----

// The messages of the graph, each with that of its related location.
[[nodiscard]] std::vector<std::string> messages_of(const flow::Graph& graph) {
    const nex::names::Resolution resolution{};
    const ownership::detail::Findings findings = ownership::detail::check_moves(
        graph, resolution, nex::kDefaultMaxDiagnostics, {.with_drop_block = {}});
    EXPECT_EQ(findings.left_out, 0U);
    std::vector<std::string> messages;
    for (const ownership::detail::Violation& violation : findings.kept) {
        EXPECT_EQ(violation.code.text(), "NX0203");
        EXPECT_EQ(violation.related.size(), 1U);
        messages.push_back(std::format(
            "{}; {}", violation.message,
            violation.related.empty() ? std::string{} : violation.related.front().message));
    }
    return messages;
}

using Messages = std::vector<std::string>;

[[nodiscard]] flow::Read payload_move(flow::TempId result, flow::Root root) {
    return {.result = result,
            .access = flow::Access::move,
            .place = {.root = root,
                      .projections = {{.kind = flow::ProjectionKind::payload, .name = "ok"}}}};
}

[[nodiscard]] flow::CallInstr taking_call(Draft& draft, flow::TempId value) {
    return {.callee = draft.callee(
                {.kind = flow::CalleeKind::builtin_function, .owner = {}, .name = "keep"}),
            .arguments = {{.value = value, .mode = flow::ArgumentMode::take}}};
}

[[nodiscard]] flow::CallInstr making_call(Draft& draft, flow::TempId result) {
    return {.result = result,
            .callee = draft.callee(
                {.kind = flow::CalleeKind::builtin_function, .owner = {}, .name = "make"}),
            .arguments = {}};
}

// A scrutinee that a call made and the binding a, which an Unpack of it takes (ADR 0056, row 25).
struct Unpacking {
    Draft draft{};
    flow::LocalId source{};
    flow::LocalId a{};
    flow::TempId value{};
    flow::BlockId entry{};
};

[[nodiscard]] Unpacking unpacking() {
    Unpacking made;
    made.source = made.draft.add_local(flow::LocalKind::scrutinee, "");
    made.a = made.draft.add_local(flow::LocalKind::binding, "a");
    made.value = made.draft.add_temp({}, true);
    made.entry = made.draft.add_block();
    return made;
}

void fill_and_unpack(Unpacking& made, flow::BlockId block) {
    made.draft.emit(block, making_call(made.draft, made.value));
    made.draft.emit(block, flow::Init{.local = made.source, .value = made.value});
    made.draft.emit(
        block,
        flow::Unpack{.source = made.source,
                     .parts = {{.path = {{.kind = flow::ProjectionKind::payload, .name = "some"}},
                                .binding = made.a}}});
}

TEST(OwnershipMoves, AnUnpackConsumesItsSourceOnce) {
    Unpacking twice = unpacking();
    fill_and_unpack(twice, twice.entry);
    twice.draft.emit(twice.entry, flow::Unpack{.source = twice.source, .parts = {}});
    twice.draft.end(twice.entry, flow::ReturnTerminator{});
    const Messages expected{"this value is used after it was moved; moved here, by this pattern"};
    EXPECT_EQ(messages_of(twice.draft.graph()), expected);

    Unpacking read = unpacking();
    fill_and_unpack(read, read.entry);
    const flow::TempId out = read.draft.add_temp({}, true);
    read.draft.emit(read.entry, flow::Read{.result = out,
                                           .access = flow::Access::move,
                                           .place = {.root = read.source, .projections = {}}});
    read.draft.end(read.entry, flow::ReturnTerminator{});
    EXPECT_EQ(messages_of(read.draft.graph()), expected);
}

// Each pass fills the binding again, a field that the pass before moved out of it included.
TEST(OwnershipMoves, AnUnpackFillsItsBindings) {
    Unpacking made = unpacking();
    const flow::TempId go_on = made.draft.add_temp({}, false);
    const flow::TempId field = made.draft.add_temp({}, true);
    const flow::BlockId body = made.draft.add_block();
    const flow::BlockId done = made.draft.add_block();
    made.draft.end(made.entry, flow::Jump{.target = body});
    fill_and_unpack(made, body);
    made.draft.emit(
        body,
        flow::Read{.result = field,
                   .access = flow::Access::move,
                   .place = {.root = made.a,
                             .projections = {{.kind = flow::ProjectionKind::field, .name = "x"}}}});
    made.draft.emit(body, flow::Const{.result = go_on, .value = true});
    made.draft.end(body, flow::Branch{.condition = go_on, .on_true = body, .on_false = done});
    made.draft.end(done, flow::ReturnTerminator{});
    EXPECT_EQ(messages_of(made.draft.graph()), Messages{});
}

TEST(OwnershipMoves, ATemporaryMadeBeforeALoopIsConsumedOnce) {
    for (const bool made_inside : {false, true}) {
        Draft draft;
        const flow::TempId value = draft.add_temp({}, true);
        const flow::TempId go_on = draft.add_temp({}, false);
        const flow::BlockId entry = draft.add_block();
        const flow::BlockId body = draft.add_block();
        const flow::BlockId done = draft.add_block();
        draft.emit(made_inside ? body : entry, making_call(draft, value));
        draft.end(entry, flow::Jump{.target = body});
        draft.emit(body, taking_call(draft, value));
        draft.emit(body, flow::Const{.result = go_on, .value = true});
        draft.end(body, flow::Branch{.condition = go_on, .on_true = body, .on_false = done});
        draft.end(done, flow::ReturnTerminator{});
        EXPECT_EQ(messages_of(draft.graph()),
                  made_inside
                      ? Messages{}
                      : Messages{"this value is moved again on a later pass of the loop; moved "
                                 "here: the parameter of `keep` is `take`, in an earlier pass of "
                                 "the loop"})
            << made_inside;
    }
}

TEST(OwnershipMoves, APayloadIsMovedOnceInARow) {
    Draft draft;
    const flow::TempId whole = draft.add_temp({}, true);
    const flow::TempId first = draft.add_temp({}, true);
    const flow::TempId second = draft.add_temp({}, true);
    const flow::BlockId entry = draft.add_block();
    draft.emit(entry, making_call(draft, whole));
    draft.emit(entry, payload_move(first, whole));
    draft.emit(entry, payload_move(second, whole));
    draft.end(entry, flow::ReturnTerminator{});
    EXPECT_EQ(messages_of(draft.graph()),
              Messages{"this value is used after it was moved; moved here, by `?` or `catch`"});
}

// Of a local that has no name, as the value of a catch is held in one.
TEST(OwnershipMoves, APayloadMovedOnABranchIsMovedAfterTheJoin) {
    for (const bool restored : {false, true}) {
        Draft draft;
        const flow::LocalId whole = draft.add_local(flow::LocalKind::join, "");
        const flow::TempId flag = draft.add_temp({}, false);
        const flow::TempId first = draft.add_temp({}, true);
        const flow::TempId second = draft.add_temp({}, true);
        const flow::TempId other = draft.add_temp({}, true);
        const flow::BlockId entry = draft.add_block();
        const flow::BlockId branch = draft.add_block();
        const flow::BlockId join = draft.add_block();
        draft.emit(entry, flow::Const{.result = flag, .value = true});
        draft.end(entry, flow::Branch{.condition = flag, .on_true = branch, .on_false = join});
        draft.emit(branch, payload_move(first, whole));
        if (restored) {
            draft.emit(branch, making_call(draft, other));
            draft.emit(branch, flow::Init{.local = whole, .value = other});
        }
        draft.end(branch, flow::Jump{.target = join});
        draft.emit(join, payload_move(second, whole));
        draft.end(join, flow::ReturnTerminator{});
        EXPECT_EQ(
            messages_of(draft.graph()),
            restored
                ? Messages{}
                : Messages{"this value is used after it was moved; moved here, by `?` or `catch`"})
            << restored;
    }
}

TEST(OwnershipMoves, APayloadIsMovedOnceInALoop) {
    Draft draft;
    const flow::TempId whole = draft.add_temp({}, true);
    const flow::TempId part = draft.add_temp({}, true);
    const flow::BlockId entry = draft.add_block();
    const flow::BlockId head = draft.add_block();
    const flow::BlockId body = draft.add_block();
    const flow::BlockId done = draft.add_block();
    draft.emit(entry, making_call(draft, whole));
    draft.end(entry, flow::Jump{.target = head});
    draft.end(head, draft.case_test({.place = {.root = whole, .projections = {}}, .name = "ok"},
                                    body, done));
    draft.emit(body, payload_move(part, whole));
    draft.end(body, flow::Jump{.target = head});
    draft.end(done, flow::ReturnTerminator{});
    // The test of the next pass is the first use, and the move is what the loop repeats.
    EXPECT_EQ(messages_of(draft.graph()),
              Messages{"this value is moved again on a later pass of the loop; moved here, by `?` "
                       "or `catch`, in an earlier pass of the loop"});
}

// Nothing runs after a return that is lowered from source, so only a graph shows these texts.
TEST(OwnershipMoves, AReturnAndAThrowSayWhereTheyMoved) {
    for (const flow::Wrap wrap : {flow::Wrap::ok, flow::Wrap::err}) {
        Draft draft;
        const flow::LocalId value = draft.add_local(flow::LocalKind::binding, "x");
        const flow::LocalId result = draft.add_local(flow::LocalKind::result, "");
        const flow::TempId moved = draft.add_temp({}, true);
        const flow::TempId again = draft.add_temp({}, true);
        const flow::BlockId entry = draft.add_block();
        const auto move = [value](flow::TempId to) {
            return flow::Read{.result = to,
                              .access = flow::Access::move,
                              .place = {.root = value, .projections = {}}};
        };
        draft.emit(entry, move(moved));
        draft.emit(entry, flow::Init{.local = result, .value = moved, .wrap = wrap});
        draft.emit(entry, move(again));
        draft.end(entry, flow::ReturnTerminator{});
        EXPECT_EQ(messages_of(draft.graph()),
                  Messages{std::format("`x` is used after it was moved; moved here, by `{}`",
                                       wrap == flow::Wrap::err ? "throw" : "return")});
    }
}

// ----- Field moves (ADR 0055) -----

// What the move checker says of each graph of the program.
[[nodiscard]] Founds found_with_fields(std::string_view program,
                                       std::size_t limit = nex::kDefaultMaxDiagnostics) {
    const flow_fixture::Lowered made =
        flow_fixture::lowered({{.path = "main", .text = std::format("{}{}", kHelpers, program)}});
    Founds founds;
    for (const flow::Graph& graph : made.graphs.graphs) {
        const ownership::detail::Findings findings = ownership::detail::check_moves(
            graph, made.typed.checked.resolution, limit, {.with_drop_block = {}});
        for (const ownership::detail::Violation& violation : findings.kept) {
            EXPECT_EQ(violation.code.text(), "NX0203") << violation.message;
            EXPECT_EQ(violation.related.size(), 1U);
            founds.push_back(
                {.line = line_of(made.typed, violation.at),
                 .message = violation.message,
                 .moved_line = violation.related.empty()
                                   ? 0
                                   : line_of(made.typed, violation.related.front().span),
                 .moved = violation.related.empty() ? std::string{}
                                                    : violation.related.front().message});
        }
    }
    return founds;
}

constexpr std::string_view kByConsume{"moved here: the parameter of `consume` is `take`"};

// The field moves on line 2 by consume, and line 3 is refused.
[[nodiscard]] Founds moved_then_used(std::string_view name) {
    return {{.line = 3,
             .message = std::format("`{}` is used after it was moved", name),
             .moved_line = 2,
             .moved = std::string{kByConsume}}};
}

TEST(OwnershipMoves, AMovedFieldCannotBeUsed) {
    for (const std::string_view use :
         {"peek(pair.first)", "consume(take pair.first)", "let n = pair.first.len", "pair.first.clear()",
          "let b = pair.first[0]"}) {
        EXPECT_EQ(found_with_fields(std::format(
                      "fn f(take pair: Pair) {{\n    consume(take pair.first)\n    {}\n}}\n", use)),
                  moved_then_used("pair.first"))
            << use;
    }
}

TEST(OwnershipMoves, AWholeUseNamesTheMovedField) {
    for (const std::string_view use :
         {"let other = pair", "let n = first_of(take pair)", "look(pair)"}) {
        EXPECT_EQ(found_with_fields(std::format("fn f(take pair: Pair) {{\n"
                                                "    consume(take pair.first)\n"
                                                "    {}\n"
                                                "}}\n"
                                                "fn look(pair: Pair) {{}}\n",
                                                use)),
                  moved_then_used("pair.first"))
            << use;
    }
}

// One report for each whole use (ADR 0055, row 12), which names the field that is moved first.
TEST(OwnershipMoves, AWholeUseWithTwoMovedFieldsIsReportedOnce) {
    for (const std::string_view use : {"let other = pair", "look(pair)"}) {
        EXPECT_EQ(found_with_fields(std::format("fn f(take pair: Pair) {{\n"
                                                "    consume(take pair.first)\n"
                                                "    consume(take pair.second)\n"
                                                "    {}\n"
                                                "}}\n"
                                                "fn look(pair: Pair) {{}}\n",
                                                use)),
                  (Founds{{.line = 4,
                           .message = "`pair.first` is used after it was moved",
                           .moved_line = 2,
                           .moved = std::string{kByConsume}}}))
            << use;
    }
    // A report that was dropped takes no room of the limit, and each value keeps its own.
    EXPECT_EQ(found_with_fields("fn f(take pair: Pair, take a: Vec<u8>) {\n"
                                "    consume(take pair.first)\n"
                                "    consume(take pair.second)\n"
                                "    let other = pair\n"
                                "    consume(take a)\n"
                                "    consume(take a)\n"
                                "}\n",
                                2),
              (Founds{{.line = 4,
                       .message = "`pair.first` is used after it was moved",
                       .moved_line = 2,
                       .moved = std::string{kByConsume}},
                      {.line = 6,
                       .message = "`a` is used after it was moved",
                       .moved_line = 5,
                       .moved = std::string{kByConsume}}}));
}

TEST(OwnershipMoves, AnotherFieldStaysUsableAndMayBeMoved) {
    EXPECT_EQ(found_with_fields("fn f(take pair: Pair) {\n"
                                "    consume(take pair.first)\n"
                                "    peek(pair.second)\n"
                                "    consume(take pair.second)\n"
                                "}\n"),
              Founds{});
}

TEST(OwnershipMoves, AStoreFillsAFieldOrTheWholeAgain) {
    for (const std::string_view refill :
         {"pair.first = fresh()", "pair = Pair { first: fresh(), second: fresh() }"}) {
        EXPECT_EQ(found_with_fields(std::format("fn f(take pair: Pair) {{\n"
                                                "    var own = pair\n"
                                                "    consume(take own.first)\n"
                                                "    consume(take own.second)\n"
                                                "    own{}\n"
                                                "    peek(own.first)\n"
                                                "}}\n",
                                                refill.substr(4))),
                  Founds{})
            << refill;
    }
}

TEST(OwnershipMoves, AStoreFillsOnlyItsOwnField) {
    EXPECT_EQ(found_with_fields("fn f() {\n"
                                "    var pair = Pair { first: fresh(), second: fresh() }\n"
                                "    consume(take pair.first)\n"
                                "    consume(take pair.second)\n"
                                "    pair.first = fresh()\n"
                                "    let other = pair\n"
                                "}\n"),
              (Founds{{.line = 6,
                       .message = "`pair.second` is used after it was moved",
                       .moved_line = 4,
                       .moved = std::string{kByConsume}}}));
}

TEST(OwnershipMoves, AStoreToAPartOfAMovedFieldDoesNotFillIt) {
    EXPECT_EQ(found_with_fields("struct Inner { n: usize, bytes: Vec<u8> }\n"
                                "struct Outer { inner: Inner }\n"
                                "fn f(take outer: Outer) { var own = outer\n"
                                "    eat(take own.inner)\n"
                                "    own.inner.n = 1\n"
                                "}\n"
                                "fn eat(take inner: Inner) {}\n"),
              (Founds{{.line = 5,
                       .message = "`own.inner` is used after it was moved",
                       .moved_line = 4,
                       .moved = "moved here: the parameter of `eat` is `take`"}}));
}

TEST(OwnershipMoves, AFieldOfAMovedValueStaysMoved) {
    EXPECT_EQ(found_with_fields("fn f() {\n"
                                "    var pair = Pair { first: fresh(), second: fresh() }\n"
                                "    let other = pair\n"
                                "    pair.first = fresh()\n"
                                "}\n"),
              (Founds{{.line = 4,
                       .message = "`pair` is used after it was moved",
                       .moved_line = 3,
                       .moved = "moved here, into `other`"}}));
}

TEST(OwnershipMoves, AFieldMovedOnABranchIsMovedAfterTheJoin) {
    EXPECT_EQ(found_with_fields("fn f(take pair: Pair, c: bool) {\n"
                                "    if c {\n"
                                "        consume(take pair.first)\n"
                                "    }\n"
                                "    peek(pair.first)\n"
                                "}\n"),
              (Founds{{.line = 5,
                       .message = "`pair.first` is used after it was moved",
                       .moved_line = 3,
                       .moved = std::string{kByConsume}}}));
    // A branch that leaves takes no part in the merge.
    EXPECT_EQ(found_with_fields("fn f(take pair: Pair, c: bool) {\n"
                                "    if c {\n"
                                "        consume(take pair.first)\n"
                                "        return\n"
                                "    }\n"
                                "    peek(pair.first)\n"
                                "}\n"),
              Founds{});
}

TEST(OwnershipMoves, AFieldMovedInALoopMustBeFilledAgain) {
    EXPECT_EQ(found_with_fields("fn f(take pair: Pair, n: usize) {\n"
                                "    for _ in 0..n {\n"
                                "        consume(take pair.first)\n"
                                "    }\n"
                                "}\n"),
              (Founds{{.line = 3,
                       .message = "`pair.first` is moved again on a later pass of the loop",
                       .moved_line = 3,
                       .moved = std::format("{}, in an earlier pass of the loop", kByConsume)}}));
    EXPECT_EQ(found_with_fields("fn f(take pair: Pair, n: usize) {\n"
                                "    var own = pair\n"
                                "    for _ in 0..n {\n"
                                "        consume(take own.first)\n"
                                "        own.first = fresh()\n"
                                "    }\n"
                                "    peek(own.first)\n"
                                "}\n"),
              Founds{});
}

TEST(OwnershipMoves, ATakeMethodMovesAFieldOfSelf) {
    for (const std::string_view moved : {"self.items", "items"}) {
        EXPECT_EQ(found_with_fields(std::format("struct Bag {{\n"
                                                "    items: Vec<u8>,\n"
                                                "    take fn empty() {{ consume({})\n"
                                                "        peek(self.items) }}\n"
                                                "}}\n",
                                                moved)),
                  (Founds{{.line = 4,
                           .message = "`self.items` is used after it was moved",
                           .moved_line = 3,
                           .moved = std::string{kByConsume}}}))
            << moved;
    }
}

TEST(OwnershipMoves, AFieldOfAGenericStructIsFollowed) {
    EXPECT_EQ(found_with_fields("struct Shelf<T> { items: Vec<T> }\n"
                                "fn f<T>(take shelf: Shelf<T>) { keep(take shelf.items)\n"
                                "    keep(take shelf.items) }\n"
                                "fn keep<T>(take value: T) { }\n"),
              (Founds{{.line = 3,
                       .message = "`shelf.items` is used after it was moved",
                       .moved_line = 2,
                       .moved = "moved here: the parameter of `keep` is `take`"}}));
}

}  // namespace
