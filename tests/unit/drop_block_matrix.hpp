// The places where a value with a drop block is cleaned, by the ways out of them (ADR 0057, rows 20
// to 23). The interpreter and native code run the same programs: LowerCleanup and NativeAgree. The
// events are worked out by hand, place by place, from docs/reference.md, Cleanup order.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace drop_block_matrix {

using Words = std::vector<std::string_view>;

// The program is what follows the helpers that both tests have. f takes how.
struct Run {
    std::string name;
    std::string program;
    std::uint64_t how{};
    std::vector<std::uint32_t> failing_allocations;
    std::vector<std::string> events;
    std::string_view end;
};

// The block of a Mark opens the file of its id, so the events say which value it ran on.
inline constexpr std::string_view kDeclarations{
    "const marks: str = \"m0m1m2m3\"\n"
    "struct Mark {\n"
    "    id: usize\n"
    "    drop { let m = open(marks[id * 2..id * 2 + 2]) catch { return } }\n"
    "}\n"
    "struct Pair { a: Mark, b: Mark }\n"
    "struct Inner { m: Mark, drop { } }\n"
    "struct Outer { a: Mark, inner: Inner, drop { } }\n"
    "struct Empty { drop { } }\n"
    "enum Held { two(Mark, Mark), none }\n"
    "fn peek(m: Mark) { }\n"
    "fn peek_both(a: Mark, b: Mark) { }\n"
    "fn eat(take m: Mark) { }\n"
    "fn eat_both(take a: Mark, take b: Mark) { }\n"
    "fn yes() -> bool => true\n"
    "fn no() -> bool => false\n"
    "fn fail() throws(Fault) { throw .other }\n"
    "fn some(how: u8) -> Option<u8> {\n"
    "    if how == 4 { return .none }\n"
    "    return .some(how)\n"
    "}\n"
    "fn failed() -> Mark throws(Fault) { throw .other }\n"
    "fn missing() -> Option<Mark> => .none\n"};

inline constexpr std::string_view kDone{"case 0"};
inline constexpr std::string_view kFault{"case 1(case 1)"};

// From words: "m1" for the block of the Mark of that id, "alloc 8" for a block of memory of that
// size and "free 8" for its end, and any other for a call of the function.
[[nodiscard]] inline std::vector<std::string> events_of(const Words& words) {
    std::vector<std::string> events{"called main.f"};
    std::size_t files = 0;
    std::size_t blocks = 0;
    std::map<std::string_view, std::size_t> live;  // the block of each size
    for (const std::string_view word : words) {
        const std::string_view size = word.substr(word.find(' ') + 1);
        if (word.size() == 2 && word.front() == 'm') {
            events.emplace_back("called main.Mark.{drop}");
            events.emplace_back("called main.open");
            events.push_back(std::format("opened {} {}", files, word));
            events.push_back(std::format("cleaned {} {}", files, word));
            ++files;
        } else if (word.starts_with("alloc ")) {
            live[size] = blocks;
            events.push_back(std::format("allocated {} provider 0 size {} align 8", blocks, size));
            ++blocks;
        } else if (word.starts_with("free ")) {
            events.push_back(
                std::format("released {} provider 0 size {} align 8", live.at(size), size));
        } else {
            events.push_back(std::format("called main.{}", word));
        }
    }
    return events;
}

// ----- A place, and then a way out while it is there -----

struct Exit {
    std::string_view name;
    std::uint64_t how{};
    Words calls;
    std::string_view end;
};

// The ways out, from the same text. 0 falls through it.
inline constexpr std::string_view kExits{"if how == 1 { return }\n"
                                         "if how == 2 { throw .other }\n"
                                         "if how == 3 { fail()? }\n"
                                         "let n = match some(how) {\n"
                                         "    .some(v) => v\n"
                                         "    .none => { return }\n"
                                         "}\n"
                                         "if n == 5 { fail() catch { return } }\n"};

[[nodiscard]] inline std::vector<Exit> exits() {
    return {{.name = "the end", .how = 0, .calls = {"some"}, .end = kDone},
            {.name = "return", .how = 1, .calls = {}, .end = kDone},
            {.name = "throw", .how = 2, .calls = {}, .end = kFault},
            {.name = "?", .how = 3, .calls = {"fail"}, .end = kFault},
            {.name = "an arm", .how = 4, .calls = {"some"}, .end = kDone},
            {.name = "a handler", .how = 5, .calls = {"some", "fail"}, .end = kDone}};
}

struct Place {
    std::string_view name;
    std::string_view before;  // the statements before the way out
    Words first;              // what they run
    Words last;               // what the way out cleans
    std::string_view after;
    bool no_memory{};
};

[[nodiscard]] inline std::vector<Place> places() {
    constexpr std::string_view kTwoPushed{"var v: Vec<Mark> = Vec.new()\n"
                                          "v.push(Mark { id: 0 }) catch { return }\n"
                                          "v.push(Mark { id: 1 }) catch { return }\n"};
    constexpr std::string_view kClosed{"}\n.none => { }\n}\n"};
    return {
        {.name = "a binding",
         .before = "let a = Mark { id: 0 }\n",
         .first = {},
         .last = {"m0"},
         .after = {}},
        {.name = "a value that is overwritten",
         .before = "var a = Mark { id: 1 }\na = Mark { id: 2 }\n",
         .first = {"m1"},
         .last = {"m2"},
         .after = {}},
        {.name = "a field that is overwritten",
         .before = "var p = Pair { a: Mark { id: 0 }, b: Mark { id: 1 } }\n"
                   "p.a = Mark { id: 2 }\n",
         .first = {"m0"},
         .last = {"m1", "m2"},
         .after = {}},
        {.name = "a discard",
         .before = "_ = Mark { id: 3 }\n",
         .first = {"m3"},
         .last = {},
         .after = {}},
        {.name = "a temporary",
         .before = "peek(Mark { id: 0 })\n",
         .first = {"peek", "m0"},
         .last = {},
         .after = {}},
        {.name = "an unbound payload",
         .before = "let h = Held.two(Mark { id: 0 }, Mark { id: 1 })\n"
                   "match take h {\n.two(_, b) => {\n",
         .first = {"m0"},
         .last = {"m1"},
         .after = kClosed},
        {.name = "a payload that is overwritten",
         .before = "var h = Held.two(Mark { id: 0 }, Mark { id: 1 })\n"
                   "match edit h {\n.two(a, _) => {\na = Mark { id: 2 }\n",
         .first = {"m0"},
         .last = {"m1", "m2"},
         .after = kClosed},
        {.name = "a field of a payload that is overwritten",
         .before = "var h: Option<Pair> = .some(Pair { a: Mark { id: 0 }, b: Mark { id: 1 } })\n"
                   "match edit h {\n.some(p) => {\np.b = Mark { id: 2 }\n",
         .first = {"m1"},
         .last = {"m2", "m0"},
         .after = kClosed},
        {.name = "payloads",
         .before = "let h = Held.two(Mark { id: 0 }, Mark { id: 1 })\nlet n0 = Held.none\n",
         .first = {},
         .last = {"m1", "m0"},
         .after = {}},
        {.name = "an Option",
         .before = "let o: Option<Mark> = .some(Mark { id: 0 })\n",
         .first = {},
         .last = {"m0"},
         .after = {}},
        {.name = "elements",
         .before = "let a = [Mark { id: 0 }, Mark { id: 1 }]\n",
         .first = {},
         .last = {"m1", "m0"},
         .after = {}},
        {.name = "nested structs",
         .before = "let o = Outer { a: Mark { id: 0 }, inner: Inner { m: Mark { id: 1 } } }\n",
         .first = {},
         .last = {"Outer.{drop}", "Inner.{drop}", "m1", "m0"},
         .after = {}},
        {.name = "the elements of a Vec",
         .before = kTwoPushed,
         .first = {"alloc 8", "alloc 16", "free 8"},
         .last = {"m1", "m0", "free 16"},
         .after = {}},
        {.name = "clear",
         .before = "var v: Vec<Mark> = Vec.new()\n"
                   "v.push(Mark { id: 0 }) catch { return }\n"
                   "v.push(Mark { id: 1 }) catch { return }\n"
                   "v.clear()\n",
         .first = {"alloc 8", "alloc 16", "free 8", "m1", "m0"},
         .last = {"free 16"},
         .after = {}},
        {.name = "elements of size zero",
         .before = "var v: Vec<Empty> = Vec.new()\n"
                   "v.push(Empty { }) catch { return }\n"
                   "v.push(Empty { }) catch { return }\n",
         .first = {},
         .last = {"Empty.{drop}", "Empty.{drop}"},
         .after = {}},
        {.name = "a push that fails",
         .before = "var v: Vec<Mark> = Vec.new()\nv.push(Mark { id: 0 }) catch { }\n",
         .first = {"m0"},
         .last = {},
         .after = {},
         .no_memory = true},
        {.name = "an insert that fails",
         .before = "var v: Vec<Mark> = Vec.new()\nv.insert(0, Mark { id: 0 }) catch { }\n",
         .first = {"m0"},
         .last = {},
         .after = {},
         .no_memory = true},
        {.name = "a value that was moved on a branch",
         .before = "let a = Mark { id: 0 }\nif yes() { eat(take a) }\n",
         .first = {"yes", "eat", "m0"},
         .last = {},
         .after = {}},
        {.name = "a value that was not moved on a branch",
         .before = "let a = Mark { id: 0 }\nif no() { eat(take a) }\n",
         .first = {"no"},
         .last = {"m0"},
         .after = {}},
        {.name = "the neighbour of a moved field",
         .before = "let p = Pair { a: Mark { id: 0 }, b: Mark { id: 1 } }\neat(take p.b)\n",
         .first = {"eat", "m1"},
         .last = {"m0"},
         .after = {}},
        {.name = "a value that was replaced",
         .before = "var a = Mark { id: 0 }\nlet old = replace(edit a, Mark { id: 1 })\n",
         .first = {},
         .last = {"m0", "m1"},
         .after = {}},
    };
}

// In f itself, and in the second pass of a loop, where the first falls through.
inline void add_runs(std::vector<Run>& all, const Place& place, const Exit& exit) {
    Words words = place.first;
    words.append_range(exit.calls);
    words.append_range(place.last);
    all.push_back(
        {.name = std::format("{}, {}", place.name, exit.name),
         .program = std::format("{}fn f(how: u8) throws(Fault) {{\n{}{}{}}}\n", kDeclarations,
                                place.before, kExits, place.after),
         .how = exit.how,
         .failing_allocations = place.no_memory ? std::vector{0U} : std::vector<std::uint32_t>{},
         .events = events_of(words),
         .end = exit.end});
    Words twice = place.first;
    twice.append_range(place.last);
    twice.append_range(words);
    all.push_back({.name = std::format("{} in a loop, {}", place.name, exit.name),
                   .program = std::format("{}fn f(how: u8) throws(Fault) {{\n"
                                          "for i in 0..2 {{\n{}if i == 1 {{\n{}}}\n{}}}\n}}\n",
                                          kDeclarations, place.before, kExits, place.after),
                   .how = exit.how,
                   .failing_allocations =
                       place.no_memory ? std::vector{0U, 1U} : std::vector<std::uint32_t>{},
                   .events = events_of(twice),
                   .end = exit.end});
}

// ----- A way out from the middle of a statement -----

struct Operand {
    std::string_view name;
    std::string_view text;  // an expression of type Mark that gives no value
    std::string_view call;
    std::string_view end;
};

inline constexpr std::array kOperands{
    Operand{.name = "?", .text = "failed()?", .call = "failed", .end = kFault},
    Operand{.name = "a handler that returns",
            .text = "failed() catch { return }",
            .call = "failed",
            .end = kDone},
    Operand{.name = "a handler that throws",
            .text = "failed() catch { throw .other }",
            .call = "failed",
            .end = kFault},
    Operand{.name = "an arm that returns",
            .text = "match missing() {\n.some(m) => m\n.none => { return }\n}",
            .call = "missing",
            .end = kDone},
    Operand{.name = "an arm that throws",
            .text = "match missing() {\n.some(m) => m\n.none => { throw .other }\n}",
            .call = "missing",
            .end = kFault}};

struct Statement {
    std::string_view name;
    std::string_view before;  // the operand
    std::string_view after;
    Words first;  // what runs before the operand
    Words last;   // what the way out cleans
};

[[nodiscard]] inline std::vector<Statement> statements() {
    return {
        {.name = "a store",
         .before = "var a = Mark { id: 1 }\na = ",
         .after = "\n",
         .first = {},
         .last = {"m1"}},
        {.name = "a discard", .before = "_ = ", .after = "\n", .first = {}, .last = {}},
        {.name = "an argument that is lent",
         .before = "peek_both(Mark { id: 0 }, ",
         .after = ")\n",
         .first = {},
         .last = {"m0"}},
        {.name = "an argument that is taken",
         .before = "eat_both(Mark { id: 0 }, ",
         .after = ")\n",
         .first = {},
         .last = {"m0"}},
        // The struct was never built, so its block does not run (row 21).
        {.name = "a struct literal",
         .before = "let o = Outer { a: Mark { id: 0 }, inner: Inner { m: ",
         .after = " } }\n",
         .first = {},
         .last = {"m0"}},
        {.name = "an array literal",
         .before = "let a = [Mark { id: 0 }, Mark { id: 1 }, ",
         .after = "]\n",
         .first = {},
         .last = {"m1", "m0"}},
        {.name = "a payload",
         .before = "let h = Held.two(Mark { id: 0 }, ",
         .after = ")\n",
         .first = {},
         .last = {"m0"}},
        {.name = "a push",
         .before = "var v: Vec<Mark> = Vec.new()\n"
                   "v.push(Mark { id: 0 }) catch { return }\n"
                   "v.push(",
         .after = ") catch { }\n",
         .first = {"alloc 8"},
         .last = {"m0", "free 8"}},
        {.name = "a replace",
         .before = "var a = Mark { id: 0 }\n_ = replace(edit a, ",
         .after = ")\n",
         .first = {},
         .last = {"m0"}},
    };
}

// ----- All of them -----

// A parameter belongs to the function that takes it, which has the ways out.
inline void add_taken(std::vector<Run>& all, const Exit& exit) {
    Words words{"hold"};
    words.append_range(exit.calls);
    words.emplace_back("m0");
    all.push_back(
        {.name = std::format("a take parameter, {}", exit.name),
         .program = std::format("{}fn hold(take m: Mark, how: u8) throws(Fault) {{\n{}}}\n"
                                "fn f(how: u8) throws(Fault) {{\n"
                                "hold(Mark {{ id: 0 }}, how)?\n}}\n",
                                kDeclarations, kExits),
         .how = exit.how,
         .failing_allocations = {},
         .events = events_of(words),
         .end = exit.end});
}

[[nodiscard]] inline std::vector<Run> runs() {
    std::vector<Run> all;
    for (const Place& place : places()) {
        for (const Exit& exit : exits()) {
            add_runs(all, place, exit);
        }
    }
    for (const Exit& exit : exits()) {
        add_taken(all, exit);
    }
    for (const Statement& statement : statements()) {
        for (const Operand& operand : kOperands) {
            Words words = statement.first;
            words.push_back(operand.call);
            words.append_range(statement.last);
            all.push_back({.name = std::format("{}, {}", statement.name, operand.name),
                           .program = std::format("{}fn f(how: u8) throws(Fault) {{\n{}{}{}}}\n",
                                                  kDeclarations, statement.before, operand.text,
                                                  statement.after),
                           .how = 0,
                           .failing_allocations = {},
                           .events = events_of(words),
                           .end = operand.end});
        }
    }
    // Of one program together, as each is built once.
    std::ranges::stable_sort(all, {}, &Run::program);
    return all;
}

}  // namespace drop_block_matrix
