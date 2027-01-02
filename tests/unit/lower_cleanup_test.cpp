// Drops, flags, stores and File (slice 9 spec, IR-ORDER, IR-MOVED, IR-TEMP, IR-STORE, IR-ERROR,
// IR-PARTS and IR-RESULT). A program runs in the interpreter, which faults on a value that is lost,
// dropped twice or overwritten, and what it opened, closed and cleaned is compared with an order
// written by hand from docs/reference.md, Cleanup order. The interpreter judges by the
// value, so each path that must drop has one that owns a File.
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/cleanup.hpp"
#include "analysis/ownership/moves.hpp"
#include "analysis_fixture.hpp"
#include "drop_block_matrix.hpp"
#include "expect_same.hpp"
#include "flow_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "ir/eval.hpp"
#include "ir/fakes.hpp"
#include "ir/ir.hpp"
#include "lower/lower.hpp"
#include "lower/lowerer.hpp"
#include "lower_fixture.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using lower_fixture::Made;
using lower_fixture::made_one;
using lower_fixture::reports;
using nex::ir::kOptionNone;
using nex::ir::kOptionSome;
using nex::ir::kResultErr;
using nex::ir::kResultOk;
using nex::ir::eval::chosen;
using nex::ir::eval::Event;
using nex::ir::eval::EventKind;
using nex::ir::eval::FakeFile;
using nex::ir::eval::file;
using nex::ir::eval::number;
using nex::ir::eval::Outcome;
using nex::ir::eval::parts;
using nex::ir::eval::reference_to;
using nex::ir::eval::Script;
using nex::ir::eval::Storage;
using nex::ir::eval::store;
using nex::ir::eval::Value;
using nex::ir::eval::vec;
using nex::ir::eval::view_of;
using Events = std::vector<std::string>;

constexpr std::string_view kHelpers{
    "import std.fs.{File, IoError}\n"
    "struct Two { x: File, y: File }\n"
    "enum Fault { lost(File), other }\n"
    "fn open(name: str) -> File throws(IoError) { return File.open(name)? }\n"
    "fn lose(take file: File) -> File throws(Fault) { throw .lost(file) }\n"
    "fn ready(file: File) -> bool => true\n"
    "fn touch(file: File) { }\n"
    "fn look(x: File, y: File) { }\n"
    "fn keep(take file: File) { }\n"
    "fn pass(take file: File) -> File => file\n"
    "fn pick(x: File, take y: File) -> File => y\n"};

[[nodiscard]] Made lowered(std::string_view program) {
    Made made = made_one(std::format("{}{}", kHelpers, program));
    EXPECT_EQ(reports(made), Events{});
    return made;
}

// "+a" for an open, "close a", "~a" for a cleanup, "failed" and "touch" for a call. Calls of open
// and of the function that runs say nothing new.
[[nodiscard]] std::string text_of(const Event& event) {
    switch (event.kind) {
        case EventKind::opened:
            return std::format("+{}", event.name);
        case EventKind::closed:
            return std::format("close {}", event.name);
        case EventKind::cleaned:
            return std::format("~{}", event.name);
        case EventKind::allocated:
            return "allocated";
        case EventKind::released:
            return "released";
        case EventKind::vec_cleaned:
            return "~Vec";
        case EventKind::failed:
            return "failed";
        case EventKind::called:
            break;
    }
    return event.name.substr(event.name.rfind('.') + 1);
}

// The files in the value, from the first part to the last.
[[nodiscard]] Events files_in(const Value& value) {
    Events names;
    std::vector<const Value*> left{&value};
    while (!left.empty()) {
        const Value* next = left.back();
        left.pop_back();
        if (const auto* held = std::get_if<FakeFile>(&next->data)) {
            names.push_back(held->name);
        }
        const std::span<const Value> of = nex::ir::eval::parts_of(*next);
        for (std::size_t at = of.size(); at > 0; --at) {
            left.push_back(&of[at - 1]);
        }
    }
    return names;
}

// "= case 1" for a value of the second case, and "= a" for one that owns the file a. Nothing for
// void.
[[nodiscard]] Events ending(const Made& made, const Outcome& outcome) {
    const auto* value = std::get_if<Value>(&outcome.end);
    if (value == nullptr) {
        return {lower_fixture::end_of(made, outcome)};
    }
    std::string text;
    if (const auto* of_case = std::get_if<nex::ir::eval::Chosen>(&value->data)) {
        text = std::format(" case {}", of_case->case_index);
    }
    for (const std::string& name : files_in(*value)) {
        text += std::format(" {}", name);
    }
    return text.empty() ? Events{} : Events{std::format("={}", text)};
}

[[nodiscard]] Events events_of(const Made& made, const Outcome& outcome) {
    Events events;
    for (const Event& event : outcome.events) {
        const bool silent = event.kind == EventKind::called &&
                            (event.name == "main.f" || event.name == "main.open");
        if (!silent) {
            events.push_back(text_of(event));
        }
    }
    events.append_range(ending(made, outcome));
    return events;
}

[[nodiscard]] Events run(const Made& made, std::vector<Value> arguments = {},
                         const Script& script = {}) {
    return events_of(made, lower_fixture::run(made, "main.f", std::move(arguments), script));
}

[[nodiscard]] Script failing_open(std::uint32_t open) { return {.failing_opens = {open}}; }

[[nodiscard]] Value flag(bool value) { return {.data = value}; }

[[nodiscard]] Value ok(Value value) { return chosen(kResultOk, {std::move(value)}); }

[[nodiscard]] Value io_error() { return chosen(kResultErr, {chosen(0)}); }

[[nodiscard]] std::string printed(const Made& made, std::string_view function) {
    const std::string all = nex::ir::print(made.lowered.module);
    const std::size_t from = all.find(std::format("\nfn {}(", function));
    if (from == std::string::npos) {
        ADD_FAILURE() << function << " is not in the text";
        return {};
    }
    return all.substr(from + 1, all.find("\nfn ", from + 1) - from);
}

[[nodiscard]] std::size_t count(std::string_view text, std::string_view word) {
    std::size_t found = 0;
    for (std::size_t at = text.find(word); at != std::string_view::npos;
         at = text.find(word, at + 1)) {
        ++found;
    }
    return found;
}

// ----- Bindings and parameters (IR-ORDER) -----

TEST(LowerCleanup, BindingsThenParametersAreCleanedInReverse) {
    const Made made = lowered("fn f(take p: File, other: File, take q: File) throws(IoError) {\n"
                              "    let x = open(\"x\")?\n"
                              "    let y = open(\"y\")?\n"
                              "    touch(x)\n"
                              "}\n");
    const auto arguments = [] {
        return std::vector{file(0, "p"), reference_to(store(file(1, "other"))), file(2, "q")};
    };
    EXPECT_EQ(run(made, arguments()),
              (Events{"+x", "+y", "touch", "~y", "~x", "~q", "~p", "= case 0"}));
    // What is not initialized yet is not cleaned.
    EXPECT_EQ(run(made, arguments(), failing_open(1)),
              (Events{"+x", "~x", "~q", "~p", "= case 1"}));
    EXPECT_EQ(run(made, arguments(), failing_open(0)), (Events{"~q", "~p", "= case 1"}));
}

TEST(LowerCleanup, WhatIsKnownToBeHeldIsDroppedWithoutATest) {
    const Made made = lowered("fn f(take p: File, take q: File) {\n"
                              "    let x = p\n"
                              "    touch(x)\n"
                              "}\n");
    EXPECT_EQ(run(made, {file(0, "p"), file(1, "q")}), (Events{"touch", "~p", "~q"}));
    const std::string text = printed(made, "main.f");
    EXPECT_EQ(count(text, "drop"), 2U) << text;
    EXPECT_EQ(count(text, "branch"), 0U) << text;
    EXPECT_EQ(count(text, "bool"), 0U) << text;
}

TEST(LowerCleanup, ReturnAndThrowCleanTheInnerScopesFirst) {
    const Made made = lowered("enum E { bad }\n"
                              "fn f(how: u8, take p: File) throws(E) {\n"
                              "    let x = open(\"x\") catch { throw .bad }\n"
                              "    if how < 2 {\n"
                              "        let y = open(\"y\") catch { throw .bad }\n"
                              "        if how == 0 { return }\n"
                              "        let z = open(\"z\") catch { throw .bad }\n"
                              "        throw .bad\n"
                              "    }\n"
                              "    let w = open(\"w\") catch { throw .bad }\n"
                              "}\n");
    EXPECT_EQ(run(made, {number(0), file(0, "p")}),
              (Events{"+x", "+y", "~y", "~x", "~p", "= case 0"}));
    EXPECT_EQ(run(made, {number(1), file(0, "p")}),
              (Events{"+x", "+y", "+z", "~z", "~y", "~x", "~p", "= case 1"}));
    EXPECT_EQ(run(made, {number(2), file(0, "p")}),
              (Events{"+x", "+w", "~w", "~x", "~p", "= case 0"}));
}

TEST(LowerCleanup, ABlockCleansWhatItDeclared) {
    const Made made = lowered("fn f(n: usize) throws(IoError) {\n"
                              "    let x = open(\"x\")?\n"
                              "    for _ in 0..n {\n"
                              "        let y = open(\"y\")?\n"
                              "        touch(y)\n"
                              "    }\n"
                              "    touch(x)\n"
                              "}\n");
    EXPECT_EQ(run(made, {number(2)}),
              (Events{"+x", "+y", "touch", "~y", "+y", "touch", "~y", "touch", "~x", "= case 0"}));
    EXPECT_EQ(run(made, {number(2)}, failing_open(2)),
              (Events{"+x", "+y", "touch", "~y", "~x", "= case 1"}));
}

TEST(LowerCleanup, TheReceiverFollowsItsMode) {
    const Made made = lowered("struct S {\n"
                              "    file: File\n"
                              "    fn peek() { }\n"
                              "    mut fn change() { }\n"
                              "    take fn end(take other: S) { }\n"
                              "}\n"
                              "fn f(take a: S, take b: S) {\n"
                              "    var c = a\n"
                              "    c.peek()\n"
                              "    c.change()\n"
                              "    c.end(take b)\n"
                              "    touch(open(\"last\") catch { return })\n"
                              "}\n");
    EXPECT_EQ(run(made, {parts({file(0, "a")}), parts({file(1, "b")})}),
              (Events{"peek", "change", "end", "~b", "~a", "+last", "touch", "~last"}));
}

TEST(LowerCleanup, WhatIsReturnedIsNotCleaned) {
    const Made made = lowered("fn f(how: Option<u8>, take a: File, take b: File) -> File {\n"
                              "    return match how { .some(_) => a, .none => b }\n"
                              "}\n");
    const auto run_with = [&made](Value how) {
        return run(made, {reference_to(store(std::move(how))), file(0, "a"), file(1, "b")});
    };
    EXPECT_EQ(run_with(chosen(kOptionSome, {number(1)})), (Events{"~b", "= a"}));
    EXPECT_EQ(run_with(chosen(kOptionNone)), (Events{"~a", "= b"}));
}

// ----- Moves (IR-MOVED) -----

TEST(LowerCleanup, AValueMovedOnOneBranchIsCleanedWhereItIsHeld) {
    const Made made = lowered("fn f(flag: bool, take p: File, take q: File) {\n"
                              "    if flag { keep(take p) }\n"
                              "    touch(q)\n"
                              "}\n");
    EXPECT_EQ(run(made, {flag(true), file(0, "p"), file(1, "q")}),
              (Events{"keep", "~p", "touch", "~q"}));
    EXPECT_EQ(run(made, {flag(false), file(0, "p"), file(1, "q")}), (Events{"touch", "~q", "~p"}));
    // One test of the program and one of the flag. The code after the branch is there once.
    const std::string text = printed(made, "main.f");
    EXPECT_EQ(count(text, "branch"), 2U) << text;
    EXPECT_EQ(count(text, "drop"), 2U) << text;
}

TEST(LowerCleanup, AFlagStartsAnewInEachPass) {
    const Made made = lowered("fn f(n: usize) throws(IoError) {\n"
                              "    for i in 0..n {\n"
                              "        let x = open(\"x\")?\n"
                              "        if i % 2 == 0 { keep(take x) }\n"
                              "        touch(open(\"t\")?)\n"
                              "    }\n"
                              "}\n");
    EXPECT_EQ(run(made, {number(3)}),
              (Events{"+x", "keep", "~x", "+t", "touch", "~t", "+x", "+t", "touch", "~t", "~x",
                      "+x", "keep", "~x", "+t", "touch", "~t", "= case 0"}));
    // The open of t fails in the first pass, where x is moved, and in the second, where it is not.
    EXPECT_EQ(run(made, {number(3)}, failing_open(1)), (Events{"+x", "keep", "~x", "= case 1"}));
    EXPECT_EQ(run(made, {number(3)}, failing_open(3)),
              (Events{"+x", "keep", "~x", "+t", "touch", "~t", "+x", "~x", "= case 1"}));
}

// x is moved in one pass, and the next one leaves before it is given a value again.
TEST(LowerCleanup, AMoveInOnePassIsSeenInTheNext) {
    const Made made = lowered("fn f(n: usize, leave: usize) throws(IoError) {\n"
                              "    var x = open(\"x\")?\n"
                              "    for i in 0..n {\n"
                              "        if i == leave { return }\n"
                              "        x = open(\"y\")?\n"
                              "        if i % 2 == 1 { keep(take x) }\n"
                              "    }\n"
                              "}\n");
    EXPECT_EQ(run(made, {number(3), number(0)}), (Events{"+x", "~x", "= case 0"}));
    EXPECT_EQ(run(made, {number(3), number(1)}), (Events{"+x", "+y", "~x", "~y", "= case 0"}));
    EXPECT_EQ(run(made, {number(3), number(2)}),
              (Events{"+x", "+y", "~x", "+y", "~y", "keep", "~y", "= case 0"}));
    // The third pass finds x empty, so its store replaces nothing.
    EXPECT_EQ(run(made, {number(3), number(9)}),
              (Events{"+x", "+y", "~x", "+y", "~y", "keep", "~y", "+y", "~y", "= case 0"}));
}

TEST(LowerCleanup, QuestionCatchAndDiscardMoveTheirOperand) {
    const Made question = lowered("fn f(flag: bool, take r: Result<File, IoError>, take p: File)"
                                  " throws(IoError) {\n"
                                  "    if flag {\n"
                                  "        let x = r?\n"
                                  "        touch(x)\n"
                                  "    } else {\n"
                                  "        _ = r\n"
                                  "    }\n"
                                  "    touch(p)\n"
                                  "}\n");
    EXPECT_EQ(run(question, {flag(true), ok(file(0, "r")), file(1, "p")}),
              (Events{"touch", "~r", "touch", "~p", "= case 0"}));
    EXPECT_EQ(run(question, {flag(false), ok(file(0, "r")), file(1, "p")}),
              (Events{"~r", "touch", "~p", "= case 0"}));
    EXPECT_EQ(run(question, {flag(true), io_error(), file(1, "p")}), (Events{"~p", "= case 1"}));

    const Made caught = lowered("fn f(take r: Result<File, IoError>, take p: File) {\n"
                                "    let x = r catch p\n"
                                "    touch(x)\n"
                                "}\n");
    EXPECT_EQ(run(caught, {ok(file(0, "r")), file(1, "p")}), (Events{"touch", "~r", "~p"}));
    EXPECT_EQ(run(caught, {io_error(), file(1, "p")}), (Events{"touch", "~p"}));
}

TEST(LowerCleanup, ACloseConsumesAlsoWhereItFails) {
    const Made made = lowered("fn f(take p: File, take q: File) throws(IoError) {\n"
                              "    p.close()?\n"
                              "    touch(q)\n"
                              "}\n");
    const auto arguments = [] { return std::vector{file(0, "p"), file(1, "q")}; };
    EXPECT_EQ(run(made, arguments()), (Events{"close p", "touch", "~q", "= case 0"}));
    EXPECT_EQ(run(made, arguments(), {.failing_closes = {0}}),
              (Events{"close p", "~q", "= case 1"}));

    const Made some = lowered("fn f(flag: bool, take p: File) {\n"
                              "    if flag { _ = p.close() }\n"
                              "}\n");
    EXPECT_EQ(run(some, {flag(true), file(0, "p")}, {.failing_closes = {0}}), (Events{"close p"}));
    EXPECT_EQ(run(some, {flag(false), file(0, "p")}), (Events{"~p"}));
}

// ----- Temporaries (IR-TEMP) -----

TEST(LowerCleanup, TemporariesAreCleanedInReverseAtTheEndOfTheirStatement) {
    const Made made = lowered("fn f() throws(IoError) {\n"
                              "    let x = open(\"x\")?\n"
                              "    look(open(\"a\")?, open(\"b\")?)\n"
                              "    let y = pick(open(\"c\")?, open(\"d\")?)\n"
                              "    touch(x)\n"
                              "}\n");
    EXPECT_EQ(run(made), (Events{"+x", "+a", "+b", "look", "~b", "~a", "+c", "+d", "pick", "~c",
                                 "touch", "~d", "~x", "= case 0"}));
    EXPECT_EQ(run(made, {}, failing_open(2)), (Events{"+x", "+a", "~a", "~x", "= case 1"}));
    EXPECT_EQ(run(made, {}, failing_open(4)),
              (Events{"+x", "+a", "+b", "look", "~b", "~a", "+c", "~c", "~x", "= case 1"}));
}

TEST(LowerCleanup, OnlyThePartsThatAreBuiltAreCleaned) {
    for (const std::string_view value :
         {R"(Two { x: open("a")?, y: open("b")? })", R"([open("a")?, open("b")?])"}) {
        const Made made = lowered(std::format("fn f(take p: File) throws(IoError) {{\n"
                                              "    let t = {}\n"
                                              "    touch(p)\n"
                                              "}}\n",
                                              value));
        EXPECT_EQ(run(made, {file(0, "p")}),
                  (Events{"+a", "+b", "touch", "~b", "~a", "~p", "= case 0"}));
        EXPECT_EQ(run(made, {file(0, "p")}, failing_open(1)),
                  (Events{"+a", "~a", "~p", "= case 1"}));
        EXPECT_EQ(run(made, {file(0, "p")}, failing_open(0)), (Events{"~p", "= case 1"}));
    }
}

// The example of the spec: what pick gives is made after the temporary of pass(a).
TEST(LowerCleanup, AJoinedValueIsCleanedByWhenItIsMade) {
    const Made made = lowered("fn f(take r: Result<File, IoError>, take a: File, take b: File) {\n"
                              "    touch(r catch pick(pass(take a), take b))\n"
                              "}\n");
    EXPECT_EQ(run(made, {io_error(), file(1, "a"), file(2, "b")}),
              (Events{"pass", "pick", "touch", "~b", "~a"}));
    EXPECT_EQ(run(made, {ok(file(0, "r")), file(1, "a"), file(2, "b")}),
              (Events{"touch", "~r", "~b", "~a"}));
}

TEST(LowerCleanup, NestedJoinsAreCleanedByWhenTheyAreMade) {
    const Made made = lowered("fn f(take r: Result<File, IoError>) throws(IoError) {\n"
                              "    look(open(\"a\")?, r catch pick(open(\"b\")?, open(\"s\") catch"
                              " pick(open(\"c\")?, open(\"d\")?)))\n"
                              "}\n");
    EXPECT_EQ(run(made, {ok(file(0, "r"))}), (Events{"+a", "look", "~r", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {io_error()}),
              (Events{"+a", "+b", "+s", "pick", "look", "~s", "~b", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {io_error()}, failing_open(2)),
              (Events{"+a", "+b", "+c", "+d", "pick", "pick", "look", "~d", "~c", "~b", "~a",
                      "= case 0"}));
    EXPECT_EQ(run(made, {io_error()}, {.failing_opens = {2, 4}}),
              (Events{"+a", "+b", "+c", "~c", "~b", "~a", "= case 1"}));
}

// e owns a file and is made before the temporaries of the handler, so an exit cleans it after them.
// Where the handler ends, e ends with it and they last to the end of the statement.
TEST(LowerCleanup, AnExitCleansTheBindingOfAHandlerInItsPlace) {
    const Made made = lowered("fn f(take p: File) throws(IoError) {\n"
                              "    touch(lose(take p) catch |e| pick(open(\"a\")?, open(\"b\")?))\n"
                              "}\n");
    EXPECT_EQ(run(made, {file(0, "p")}),
              (Events{"lose", "+a", "+b", "pick", "~p", "touch", "~b", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {file(0, "p")}, failing_open(1)),
              (Events{"lose", "+a", "~a", "~p", "= case 1"}));
    EXPECT_EQ(run(made, {file(0, "p")}, failing_open(0)), (Events{"lose", "~p", "= case 1"}));
}

// The exits from the handler and the one after it share the scope ends of the statement. What the
// first have dropped with e, in its place, is not dropped again there.
TEST(LowerCleanup, WhatAnExitDroppedEarlyIsNotDroppedAgain) {
    const Made made = lowered("fn f(take p: File) throws(IoError) {\n"
                              "    look(lose(take p) catch |e| pick(open(\"a\")?, open(\"b\")?),"
                              " open(\"c\")?)\n"
                              "}\n");
    EXPECT_EQ(run(made, {file(0, "p")}), (Events{"lose", "+a", "+b", "pick", "~p", "+c", "look",
                                                 "~c", "~b", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {file(0, "p")}, failing_open(1)),
              (Events{"lose", "+a", "~a", "~p", "= case 1"}));
    EXPECT_EQ(run(made, {file(0, "p")}, failing_open(2)),
              (Events{"lose", "+a", "+b", "pick", "~p", "~b", "~a", "= case 1"}));

    // One exit from the handler, where the temporary is known to be held.
    const Made known = lowered("fn f(take p: File, take q: File) throws(IoError) {\n"
                               "    look(lose(take p) catch |e| pick(pass(take q), open(\"b\")?),"
                               " open(\"c\")?)\n"
                               "}\n");
    EXPECT_EQ(run(known, {file(0, "p"), file(1, "q")}, failing_open(0)),
              (Events{"lose", "pass", "~q", "~p", "= case 1"}));
    EXPECT_EQ(run(known, {file(0, "p"), file(1, "q")}, failing_open(1)),
              (Events{"lose", "pass", "+b", "pick", "~p", "~b", "~q", "= case 1"}));
}

TEST(LowerCleanup, AScrutineeIsCleanedAfterItsArms) {
    const Made made = lowered("fn f(take p: File) throws(IoError) {\n"
                              "    match open(\"s\") {\n"
                              "        .ok(_) => look(open(\"a\")?, open(\"b\")?)\n"
                              "        .err(_) => touch(p)\n"
                              "    }\n"
                              "    match open(\"w\") {\n        whole => {\n"
                              "            touch(p)\n            _ = whole\n        }\n    }\n"
                              "}\n");
    // What no binding takes of the temporary is cleaned on entry to its arm (ADR 0056).
    EXPECT_EQ(run(made, {file(0, "p")}), (Events{"+s", "~s", "+a", "+b", "look", "~b", "~a", "+w",
                                                 "touch", "~w", "~p", "= case 0"}));
    EXPECT_EQ(run(made, {file(0, "p")}, failing_open(0)),
              (Events{"touch", "+w", "touch", "~w", "~p", "= case 0"}));
    EXPECT_EQ(run(made, {file(0, "p")}, failing_open(2)),
              (Events{"+s", "~s", "+a", "~a", "~p", "= case 1"}));
}

// The right operand runs in every second pass, and only there is there a temporary to clean.
TEST(LowerCleanup, AnOperandThatDidNotRunHasNothingToClean) {
    const Made made = lowered("fn f(n: usize, take p: File) throws(IoError) {\n"
                              "    for i in 0..n {\n"
                              "        if i % 2 == 0 && ready(open(\"t\")?) { touch(p) }\n"
                              "    }\n"
                              "}\n");
    EXPECT_EQ(
        run(made, {number(4), file(0, "p")}),
        (Events{"+t", "ready", "touch", "~t", "+t", "ready", "touch", "~t", "~p", "= case 0"}));
    EXPECT_EQ(run(made, {number(4), file(0, "p")}, failing_open(1)),
              (Events{"+t", "ready", "touch", "~t", "~p", "= case 1"}));
}

// ----- Stores (IR-STORE) -----

TEST(LowerCleanup, AStoreMakesTheNewValueAndThenCleansTheOld) {
    // y begins after x is first initialized, so x keeps its place after it.
    const Made local = lowered("fn f() throws(IoError) {\n"
                               "    var x = open(\"a\")?\n"
                               "    let y = open(\"y\")?\n"
                               "    x = open(\"b\")?\n"
                               "    touch(x)\n"
                               "}\n");
    EXPECT_EQ(run(local), (Events{"+a", "+y", "+b", "~a", "touch", "~y", "~b", "= case 0"}));
    EXPECT_EQ(run(local, {}, failing_open(2)), (Events{"+a", "+y", "~y", "~a", "= case 1"}));

    const Made parameters = lowered("fn f(take p: File, mut q: File) throws(IoError) {\n"
                                    "    p = open(\"a\")?\n"
                                    "    q = open(\"b\")?\n"
                                    "}\n");
    const std::shared_ptr<Storage> edited = store(file(1, "q"));
    EXPECT_EQ(run(parameters, {file(0, "p"), reference_to(edited)}),
              (Events{"+a", "~p", "+b", "~q", "~a", "= case 0"}));
    EXPECT_EQ(files_in(edited->value), Events{"b"});
    const std::shared_ptr<Storage> kept = store(file(1, "q"));
    EXPECT_EQ(run(parameters, {file(0, "p"), reference_to(kept)}, failing_open(1)),
              (Events{"+a", "~p", "~a", "= case 1"}));
    EXPECT_EQ(files_in(kept->value), Events{"q"});
}

TEST(LowerCleanup, AStoreToAPartCleansWhatWasThere) {
    const Made fields = lowered("fn f(mut t: Two, take p: File) throws(IoError) {\n"
                                "    t.x = open(\"a\")?\n"
                                "    t.y = p\n"
                                "}\n");
    const std::shared_ptr<Storage> pair = store(parts({file(0, "x"), file(1, "y")}));
    EXPECT_EQ(run(fields, {reference_to(pair), file(2, "p")}),
              (Events{"+a", "~x", "~y", "= case 0"}));
    EXPECT_EQ(files_in(pair->value), (Events{"a", "p"}));
}

TEST(LowerCleanup, AStoreToAnElementCleansWhatWasThere) {
    for (const std::string_view type : {"[File; 3]", "Vec<File>", "ViewMut<File>"}) {
        const Made elements = lowered(std::format("fn f(mut files: {}, i: usize, take p: File) {{ "
                                                  "files[i] = p }}\n",
                                                  type));
        const std::vector<Value> values{file(0, "a"), file(1, "b"), file(2, "c")};
        const std::shared_ptr<Storage> all =
            store(type.starts_with("Vec") ? vec(3, values) : parts(values));
        const Value lent = type.starts_with("ViewMut") ? view_of(all) : reference_to(all);
        EXPECT_EQ(run(elements, {lent, number(1), file(4, "p")}), (Events{"~b"})) << type;
        EXPECT_EQ(files_in(all->value), (Events{"a", "p", "c"})) << type;
        // No cleanup follows a trap.
        EXPECT_EQ(run(elements, {lent, number(3), file(5, "q")}),
                  (Events{"trap index at 'files[i]'"}))
            << type;
    }
}

TEST(LowerCleanup, AStoreToAPartOfALocalAndOfTheReceiver) {
    const Made made = lowered("struct S {\n"
                              "    n: u8\n"
                              "    file: Option<File>\n"
                              "    mut fn reset(take next: File) { file = .some(next) }\n"
                              "    mut fn drop_it() { self.file = .none }\n"
                              "}\n"
                              "fn f(take a: File, take b: File) {\n"
                              "    var s = S { n: 1, file: .some(a) }\n"
                              "    s.n = 2\n"
                              "    s.reset(take b)\n"
                              "    s.drop_it()\n"
                              "    s.file = .none\n"
                              "}\n");
    EXPECT_EQ(run(made, {file(0, "a"), file(1, "b")}), (Events{"reset", "~a", "drop_it", "~b"}));
}

// The right side fails before the old value is touched.
TEST(LowerCleanup, AStoreToAPartWhoseRightSideFailsKeepsTheOldValue) {
    const Made field = lowered("fn f(mut t: Two) throws(IoError) { t.x = open(\"n\")? }\n");
    const std::shared_ptr<Storage> pair = store(parts({file(0, "x"), file(1, "y")}));
    EXPECT_EQ(run(field, {reference_to(pair)}, failing_open(0)), Events{"= case 1"});
    EXPECT_EQ(files_in(pair->value), (Events{"x", "y"}));

    const Made element = lowered("fn f(mut files: Vec<File>, i: usize) throws(IoError) {\n"
                                 "    files[i] = open(\"n\")?\n"
                                 "}\n");
    const std::shared_ptr<Storage> all = store(vec(2, {file(0, "a"), file(1, "b")}));
    EXPECT_EQ(run(element, {reference_to(all), number(1)}, failing_open(0)), Events{"= case 1"});
    EXPECT_EQ(files_in(all->value), (Events{"a", "b"}));
}

TEST(LowerCleanup, AStoreToAFieldOfAnElement) {
    const Made made = lowered("fn f(mut pairs: [Two; 2], i: usize, take p: File) {\n"
                              "    pairs[i].x = p\n"
                              "}\n");
    const std::shared_ptr<Storage> pairs =
        store(parts({parts({file(0, "a"), file(1, "b")}), parts({file(2, "c"), file(3, "d")})}));
    EXPECT_EQ(run(made, {reference_to(pairs), number(1), file(4, "p")}), Events{"~c"});
    EXPECT_EQ(files_in(pairs->value), (Events{"a", "b", "p", "d"}));
    // No cleanup follows a trap.
    EXPECT_EQ(run(made, {reference_to(pairs), number(2), file(5, "q")}),
              Events{"trap index at 'pairs[i]'"});
}

// The ownership check rejects a write to a temporary, so it is left out here. The right side comes
// first, and the store cleans the x of the temporary before the statement cleans the rest.
TEST(LowerCleanup, AStoreToAFieldOfATemporary) {
    Made made{.typed = analysis_fixture::type_check(
                  {{.path = "main",
                    .text = std::format("{}fn two() -> Two throws(IoError) {{\n"
                                        "    return Two {{ x: open(\"x\")?, y: open(\"y\")? }}\n"
                                        "}}\n"
                                        "fn f() throws(IoError) {{ two()?.x = open(\"n\")? }}\n",
                                        kHelpers)}},
                  {.keep_constants = true}),
              .lowered = {}};
    const auto& [checked, analysis] = made.typed;
    auto lowering = nex::lower::lower(checked.map, checked.package, checked.resolution, analysis);
    ASSERT_TRUE(lowering.has_value()) << lowering.error();
    made.lowered = *std::move(lowering);
    EXPECT_EQ(run(made), (Events{"+n", "two", "+x", "+y", "~x", "~y", "~n", "= case 0"}));
    EXPECT_EQ(run(made, {}, failing_open(0)), Events{"= case 1"});
    EXPECT_EQ(run(made, {}, failing_open(1)), (Events{"+n", "two", "~n", "= case 1"}));
    EXPECT_EQ(run(made, {}, failing_open(2)), (Events{"+n", "two", "+x", "~x", "~n", "= case 1"}));
}

TEST(LowerCleanup, AStoreToAMovedVarCleansNothing) {
    const Made passed = lowered("fn f(take p: File) {\n"
                                "    var x = p\n"
                                "    x = pass(take x)\n"
                                "    touch(x)\n"
                                "}\n");
    EXPECT_EQ(run(passed, {file(0, "p")}), (Events{"pass", "touch", "~p"}));

    const Made some = lowered("fn f(flag: bool, take p: File, take q: File) {\n"
                              "    var x = p\n"
                              "    if flag { keep(take x) }\n"
                              "    x = q\n"
                              "    touch(x)\n"
                              "}\n");
    EXPECT_EQ(run(some, {flag(true), file(0, "p"), file(1, "q")}),
              (Events{"keep", "~p", "touch", "~q"}));
    EXPECT_EQ(run(some, {flag(false), file(0, "p"), file(1, "q")}), (Events{"~p", "touch", "~q"}));
}

// ----- Errors (IR-ERROR) -----

TEST(LowerCleanup, AHandlerThatConvertsTheErrorTransfersTheFileOnce) {
    const Made made = lowered("enum RecordsError { unreadable }\n"
                              "fn open_records() -> File throws(RecordsError) {\n"
                              "    let file = File.open(\"records\") catch |err| {\n"
                              "        throw .unreadable\n"
                              "    }\n"
                              "    return file\n"
                              "}\n"
                              "fn f() throws(RecordsError) {\n"
                              "    let file = open_records()?\n"
                              "    _ = file.close()\n"
                              "}\n");
    EXPECT_EQ(run(made), (Events{"open_records", "+records", "close records", "= case 0"}));
    EXPECT_EQ(run(made, {}, failing_open(0)), (Events{"open_records", "= case 1"}));
}

TEST(LowerCleanup, AnErrorThatOwnsAFileIsPassedOnOrCleaned) {
    const Made passed = lowered("fn f(take p: File, take q: File) throws(Fault) {\n"
                                "    let x = lose(take p)?\n"
                                "}\n");
    EXPECT_EQ(run(passed, {file(0, "p"), file(1, "q")}), (Events{"lose", "~q", "= case 1 p"}));
    const Made caught = lowered("fn f(take p: File, take q: File) {\n"
                                "    let x = lose(take p) catch |e| {\n"
                                "        touch(q)\n"
                                "        return\n"
                                "    }\n"
                                "}\n");
    EXPECT_EQ(run(caught, {file(0, "p"), file(1, "q")}), (Events{"lose", "touch", "~p", "~q"}));
    const Made unnamed = lowered("fn f(take p: File, take q: File) {\n"
                                 "    touch(lose(take p) catch q)\n"
                                 "}\n");
    EXPECT_EQ(run(unnamed, {file(0, "p"), file(1, "q")}), (Events{"lose", "touch", "~q", "~p"}));
}

TEST(LowerCleanup, AnErrorThatOwnsAFileIsWrappedInAnother) {
    const Made made = lowered("enum Outer { plain, wrapped(Fault) }\n"
                              "fn f(take p: File, take q: File) throws(Outer) {\n"
                              "    touch(lose(take p) catch |e| { throw .wrapped(e) })\n"
                              "}\n");
    const Outcome outcome = lower_fixture::run(made, "main.f", {file(0, "p"), file(1, "q")});
    EXPECT_EQ(events_of(made, outcome), (Events{"lose", "~q", "= case 1 p"}));
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, chosen(kResultErr, {chosen(1, {chosen(0, {file(0, "p")})})}));
}

// ? wraps an error that owns a file in a from case (ADR 0044). The bindings, the temporary and the
// parameter that are live are cleaned at the ?, and the file in the error once, by its handler.
TEST(LowerCleanup, AnErrorThatOwnsAFileIsWrappedByQuestionAndCleanedOnce) {
    const Made made = lowered("enum Outer { wrapped(from Fault), io(from IoError) }\n"
                              "fn wrap(take p: File, take q: File) throws(Outer) {\n"
                              "    let x = open(\"x\")?\n"
                              "    look(open(\"a\")?, lose(take p)?)\n"
                              "}\n"
                              "fn f(take p: File, take q: File) {\n"
                              "    wrap(take p, take q) catch |e| { return }\n"
                              "}\n");
    EXPECT_EQ(run(made, {file(0, "p"), file(1, "q")}),
              (Events{"wrap", "+x", "+a", "lose", "~a", "~x", "~q", "~p"}));
    const Outcome outcome = lower_fixture::run(made, "main.wrap", {file(0, "p"), file(1, "q")});
    const auto* value = std::get_if<Value>(&outcome.end);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, chosen(kResultErr, {chosen(0, {chosen(0, {file(0, "p")})})}));
}

// The failure of a test takes the error, and what it owns is cleaned once.
TEST(LowerCleanup, AFailedTestCleansItsErrorOnce) {
    const Made made = lowered("fn risky() -> File throws(Fault) {\n"
                              "    return lose(open(\"a\") catch { throw .other })?\n"
                              "}\n"
                              "test \"t\" { touch(risky()?) }\n");
    const Outcome outcome = lower_fixture::run(made, "\"t\"", {});
    EXPECT_EQ(events_of(made, outcome), (Events{"\"t\"", "risky", "+a", "lose", "~a", "failed"}));
    EXPECT_EQ(outcome.failures.size(), 1U);
}

// ----- Parts (IR-PARTS) -----

// Cleans one value of the type, which a take parameter holds or, as a Result must be handled, a
// discard takes.
[[nodiscard]] Events cleaned(std::string_view type, Value value) {
    return run(lowered(std::format("struct Deep {{ n: u8, first: File, two: Two, last: [File; 2] "
                                   "}}\n"
                                   "enum Many {{ none, both(File, u8, File), one(Two) }}\n"
                                   "fn f(take value: {}) {{ {} }}\n",
                                   type, type.starts_with("Result") ? "_ = value" : "")),
               {std::move(value)});
}

// The files with this number and the next: f0 and f1 from 0.
[[nodiscard]] Value two(std::uint32_t from) {
    return parts(
        {file(from, std::format("f{}", from)), file(from + 1, std::format("f{}", from + 1))});
}

TEST(LowerCleanup, ThePartsOfAValueAreCleanedInReverse) {
    EXPECT_EQ(cleaned("Two", two(0)), (Events{"~f1", "~f0"}));
    EXPECT_EQ(cleaned("[File; 2]", two(0)), (Events{"~f1", "~f0"}));
    EXPECT_EQ(cleaned("Deep", parts({number(1), file(0, "f0"), two(1), two(3)})),
              (Events{"~f4", "~f3", "~f2", "~f1", "~f0"}));
}

TEST(LowerCleanup, TheActiveCaseIsCleaned) {
    EXPECT_EQ(cleaned("Many", chosen(0)), Events{});
    EXPECT_EQ(cleaned("Many", chosen(1, {file(0, "f0"), number(1), file(1, "f1")})),
              (Events{"~f1", "~f0"}));
    EXPECT_EQ(cleaned("Many", chosen(2, {two(0)})), (Events{"~f1", "~f0"}));
    EXPECT_EQ(cleaned("Option<Two>", chosen(kOptionSome, {two(0)})), (Events{"~f1", "~f0"}));
    EXPECT_EQ(cleaned("Option<Two>", chosen(kOptionNone)), Events{});
    EXPECT_EQ(cleaned("Result<File, IoError>", ok(file(0, "f0"))), Events{"~f0"});
    EXPECT_EQ(cleaned("Result<File, IoError>", io_error()), Events{});
}

TEST(LowerCleanup, AVecIsCleanedAfterItsElements) {
    EXPECT_EQ(cleaned("Vec<File>", vec(2, {file(0, "f0"), file(1, "f1")})),
              (Events{"~f1", "~f0", "released", "~Vec"}));
    EXPECT_EQ(cleaned("String", nex::ir::eval::string(0, "text")), Events{"~String"});
}

// A Vec that is made here is released at the end, and a value that is removed or popped and not
// kept is cleaned up.
TEST(LowerCleanup, WhatAVecGivesOrHoldsIsCleanedOnce) {
    const Made made = lowered("fn made(take a: File, take b: File, take c: File)"
                              " throws(AllocError) {\n"
                              "    var files: Vec<File> = Vec.new()\n"
                              "    files.push(take a)?\n"
                              "    files.push(take b)?\n"
                              "    files.push(take c)?\n"
                              "    _ = files.remove(0)\n"
                              "    _ = files.pop()\n"
                              "}\n");
    const Outcome outcome =
        lower_fixture::run(made, "main.made", {file(1, "a"), file(2, "b"), file(3, "c")});
    EXPECT_EQ(events_of(made, outcome),
              (Events{"made", "allocated", "allocated", "released", "allocated", "released", "~a",
                      "~c", "~b", "released", "~Vec", "= case 0"}));
}

// ----- Results (IR-RESULT) -----

TEST(LowerCleanup, AFreshResultIsBuiltInPlaceAndANamedOneIsMoved) {
    const Made made = lowered("fn fresh(name: str) -> Result<File, IoError> {\n"
                              "    return File.open(name)\n"
                              "}\n"
                              "fn wrapped(take p: File) -> File throws(IoError) {\n"
                              "    return pass(take p)\n"
                              "}\n"
                              "fn named(take p: File) -> File {\n"
                              "    let x = pass(take p)\n"
                              "    return x\n"
                              "}\n"
                              "fn f(take p: File) throws(IoError) {\n"
                              "    let a = fresh(\"a\")?\n"
                              "    let b = wrapped(take a)?\n"
                              "    look(named(take b), p)\n"
                              "    _ = fresh(\"c\")\n"
                              "}\n");
    EXPECT_EQ(run(made, {file(0, "p")}),
              (Events{"fresh", "+a", "wrapped", "pass", "named", "pass", "look", "~a", "fresh",
                      "+c", "~c", "~p", "= case 0"}));
    EXPECT_EQ(run(made, {file(0, "p")}, failing_open(1)),
              (Events{"fresh", "+a", "wrapped", "pass", "named", "pass", "look", "~a", "fresh",
                      "~p", "= case 0"}));
    // Nothing is moved into the result of the first, and the case is set after the second.
    const std::string fresh = printed(made, "main.fresh");
    EXPECT_EQ(count(fresh, "move"), 0U) << fresh;
    EXPECT_EQ(count(fresh, "drop"), 0U) << fresh;
    const std::string wrapped = printed(made, "main.wrapped");
    EXPECT_EQ(count(wrapped, "move"), 1U) << wrapped;  // of p, into the argument
    EXPECT_TRUE(wrapped.contains(".ok.0 = call main.pass(")) << wrapped;
    EXPECT_EQ(count(wrapped, "set_case"), 1U) << wrapped;
    EXPECT_EQ(count(printed(made, "main.named"), "move"), 4U);  // p, x, and x to the result
}

// The default of a field makes a value of its own each time.
TEST(LowerCleanup, ADefaultMakesAValueThatIsCleaned) {
    const Made made = lowered("fn fallback() -> File { return open(\"d\") catch fallback() }\n"
                              "struct S { file: File = fallback(), n: u8, more: File }\n"
                              "fn f(take p: File) throws(IoError) {\n"
                              "    let s = S { n: 1, more: open(\"m\")? }\n"
                              "    touch(p)\n"
                              "}\n");
    EXPECT_EQ(run(made, {file(0, "p")}),
              (Events{"+m", "file", "fallback", "+d", "touch", "~m", "~d", "~p", "= case 0"}));
}

// ----- Field moves (ADR 0055) -----

// The move check accepts each body, so what the interpreter runs is a program of the language.
[[nodiscard]] Made lowered_with_fields(std::string_view program) {
    Made made{.typed = analysis_fixture::type_check(
                  {{.path = "main",
                    .text = std::format("{}struct Three {{ a: File, b: File, c: File }}\n{}",
                                        kHelpers, program)}},
                  {.keep_constants = true}),
              .lowered = {}};
    const auto& [checked, analysis] = made.typed;
    EXPECT_EQ(names_fixture::reported_of(checked, analysis.diagnostics),
              std::vector<names_fixture::Reported>{});
    const auto graphs = nex::analysis::flow::build_graphs(checked.map, checked.package,
                                                          checked.resolution, analysis);
    for (const nex::analysis::flow::Graph& graph : graphs.graphs) {
        const auto found = nex::analysis::ownership::detail::check_moves(
            graph, checked.resolution, nex::kDefaultMaxDiagnostics, {.with_drop_block = {}});
        for (const auto& violation : found.kept) {
            ADD_FAILURE() << violation.message;
        }
    }
    auto lowered =
        nex::lower::lower(checked.map, checked.package, checked.resolution, analysis, {});
    if (!lowered) {
        ADD_FAILURE() << "a fault of the compiler: " << lowered.error();
        return made;
    }
    made.lowered = std::move(*lowered);
    EXPECT_EQ(reports(made), Events{});
    return made;
}

constexpr std::string_view kThree{
    "    var t = Three { a: open(\"a\")?, b: open(\"b\")?, c: open(\"c\")? }\n"};

[[nodiscard]] Events opened_three(Events then) {
    Events events{"+a", "+b", "+c"};
    events.append_range(std::move(then));
    return events;
}

// f(how: u8), which makes t of three files and then does the rest.
[[nodiscard]] Made with_three(std::string_view rest) {
    return lowered_with_fields(std::format("enum E {{ bad }}\n"
                                           "fn eat(take t: Three) {{ }}\n"
                                           "fn f(how: u8) throws(IoError) {{\n{}{}}}\n",
                                           kThree, rest));
}

TEST(LowerCleanup, AMovedFieldIsSkippedAndTheRestAreCleanedInReverse) {
    const Made one = with_three("    keep(take t.b)\n");
    EXPECT_EQ(run(one, {number(0)}), opened_three({"keep", "~b", "~c", "~a", "= case 0"}));
    const Made two = with_three("    keep(take t.a)\n    keep(take t.c)\n");
    EXPECT_EQ(run(two, {number(0)}), opened_three({"keep", "~a", "keep", "~c", "~b", "= case 0"}));
    const Made all = with_three("    keep(take t.a)\n    keep(take t.c)\n    keep(take t.b)\n");
    EXPECT_EQ(run(all, {number(0)}),
              opened_three({"keep", "~a", "keep", "~c", "keep", "~b", "= case 0"}));
}

TEST(LowerCleanup, AStoreFillsAFieldAgain) {
    const Made refilled =
        with_three("    let d = open(\"d\")?\n    keep(take t.b)\n    t.b = d\n    touch(t.a)\n");
    EXPECT_EQ(run(refilled, {number(0)}),
              opened_three({"+d", "keep", "~b", "touch", "~c", "~d", "~a", "= case 0"}));
    // What is held again is one value again, so it is dropped with one instruction and no flag.
    const std::string text = printed(refilled, "main.f");
    EXPECT_TRUE(text.contains("drop %2\n")) << text;
    // A store to a field that is held drops the old value of it, also where the body moves it.
    const Made held = with_three("    t.b = open(\"d\")?\n    keep(take t.b)\n");
    EXPECT_EQ(run(held, {number(0)}),
              opened_three({"+d", "~b", "keep", "~d", "~c", "~a", "= case 0"}));
}

TEST(LowerCleanup, AStoreToTheWholeDropsWhatIsStillHeld) {
    const Made made =
        with_three("    keep(take t.b)\n"
                   "    t = Three { a: open(\"x\")?, b: open(\"y\")?, c: open(\"z\")? }\n");
    EXPECT_EQ(run(made, {number(0)}), opened_three({"keep", "~b", "+x", "+y", "+z", "~c", "~a",
                                                    "~z", "~y", "~x", "= case 0"}));
}

TEST(LowerCleanup, AFieldMovedOnOneBranchHasAFlag) {
    const Made made = with_three("    if how == 1 { keep(take t.b) }\n"
                                 "    if how == 2 { keep(take t.c) }\n"
                                 "    if how == 3 { t.b = open(\"d\")? }\n");
    EXPECT_EQ(run(made, {number(0)}), opened_three({"~c", "~b", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {number(1)}), opened_three({"keep", "~b", "~c", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {number(2)}), opened_three({"keep", "~c", "~b", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {number(3)}), opened_three({"+d", "~b", "~c", "~d", "~a", "= case 0"}));
}

TEST(LowerCleanup, AStoreAfterAMoveOnOneBranchDropsOnlyWhatIsHeld) {
    const Made field = with_three("    if how == 1 { keep(take t.b) }\n    t.b = open(\"d\")?\n");
    EXPECT_EQ(run(field, {number(0)}), opened_three({"+d", "~b", "~c", "~d", "~a", "= case 0"}));
    EXPECT_EQ(run(field, {number(1)}),
              opened_three({"keep", "~b", "+d", "~c", "~d", "~a", "= case 0"}));
    const Made whole =
        with_three("    if how == 1 { keep(take t.b) } else if how == 2 { eat(take t) }\n"
                   "    t = Three { a: open(\"x\")?, b: open(\"y\")?, c: open(\"z\")? }\n");
    const Events after{"~z", "~y", "~x", "= case 0"};
    const auto expected = [](Events before) {
        before.append_range(Events{"+x", "+y", "+z"});
        return before;
    };
    const auto ended = [&after](Events events, const Events& old) {
        events.append_range(old);
        events.append_range(after);
        return events;
    };
    EXPECT_EQ(run(whole, {number(0)}), opened_three(ended(expected({}), {"~c", "~b", "~a"})));
    EXPECT_EQ(run(whole, {number(1)}), opened_three(ended(expected({"keep", "~b"}), {"~c", "~a"})));
    EXPECT_EQ(run(whole, {number(2)}),
              opened_three(ended(expected({"eat", "~c", "~b", "~a"}), {})));
}

// The whole is moved on one way and a field on another: the flag of the whole is tested first.
TEST(LowerCleanup, TheWholeIsTestedBeforeItsFields) {
    const Made made =
        with_three("    if how == 1 { keep(take t.b) } else if how == 2 { eat(take t) }\n");
    EXPECT_EQ(run(made, {number(0)}), opened_three({"~c", "~b", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {number(1)}), opened_three({"keep", "~b", "~c", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {number(2)}), opened_three({"eat", "~c", "~b", "~a", "= case 0"}));
}

TEST(LowerCleanup, EveryExitBetweenAMoveAndItsRefillDropsWhatIsHeld) {
    const Made made = lowered_with_fields(std::format(
        "enum E {{ bad }}\n"
        "fn f(how: u8, pick: Option<u8>) throws(E) {{\n"
        "    var t = Three {{ a: open(\"a\") catch {{ throw .bad }}, b: open(\"b\") catch "
        "{{ throw .bad }}, c: open(\"c\") catch {{ throw .bad }} }}\n"
        "    keep(take t.b)\n"
        "    if how == 1 {{ return }}\n"
        "    if how == 2 {{ throw .bad }}\n"
        "    let w = open(\"w\") catch {{ return }}\n"
        "    let n = match pick {{ .some(x) => x, .none => {{ return }} }}\n"
        "    assert(how != 3)\n"
        "    t.b = open(\"d\") catch {{ throw .bad }}\n"
        "}}\n"));
    const auto some = [] { return reference_to(store(chosen(kOptionSome, {number(1)}))); };
    const auto none = [] { return reference_to(store(chosen(kOptionNone))); };
    const Events moved{"keep", "~b"};
    const auto after = [&moved](const Events& then) {
        Events events = opened_three(moved);
        events.append_range(then);
        return events;
    };
    expect_same(run(made, {number(0), some()}),
                after({"+w", "+d", "~w", "~c", "~d", "~a", "= case 0"}));
    expect_same(run(made, {number(1), some()}), after({"~c", "~a", "= case 0"}));
    expect_same(run(made, {number(2), some()}), after({"~c", "~a", "= case 1"}));
    expect_same(run(made, {number(0), some()}, failing_open(3)), after({"~c", "~a", "= case 0"}));
    expect_same(run(made, {number(0), none()}), after({"+w", "~w", "~c", "~a", "= case 0"}));
    expect_same(run(made, {number(0), some()}, failing_open(4)),
                after({"+w", "~w", "~c", "~a", "= case 1"}));
    // A trap cleans nothing.
    const Events trapped = run(made, {number(3), some()});
    ASSERT_EQ(trapped.size(), 7U) << ::testing::PrintToString(trapped);
    expect_same(trapped[5], "+w");
    EXPECT_TRUE(trapped.back().starts_with("trap assertion")) << trapped.back();
}

TEST(LowerCleanup, AQuestionMarkAfterAMoveDropsWhatIsHeld) {
    const Made made = with_three("    keep(take t.b)\n    t.b = open(\"d\")?\n");
    EXPECT_EQ(run(made, {number(0)}, failing_open(3)),
              opened_three({"keep", "~b", "~c", "~a", "= case 1"}));
}

TEST(LowerCleanup, ALoopCarriesTheStateOfItsFields) {
    const Made outer = with_three("    for _ in 0..how {\n"
                                  "        keep(take t.b)\n"
                                  "        t.b = open(\"d\")?\n"
                                  "    }\n");
    EXPECT_EQ(run(outer, {number(2)}),
              opened_three({"keep", "~b", "+d", "keep", "~d", "+d", "~c", "~d", "~a", "= case 0"}));
    const Made inner =
        lowered_with_fields("fn f(n: u8) throws(IoError) {\n"
                            "    for i in 0..n {\n"
                            "        let t = Two { x: open(\"x\")?, y: open(\"y\")? }\n"
                            "        if i == 1 { keep(take t.x) }\n"
                            "    }\n"
                            "}\n");
    EXPECT_EQ(run(inner, {number(3)}), (Events{"+x", "+y", "~y", "~x", "+x", "+y", "keep", "~x",
                                               "~y", "+x", "+y", "~y", "~x", "= case 0"}));
}

TEST(LowerCleanup, ATakeParameterAndSelfAreCleanedFieldByField) {
    const Made made = lowered_with_fields(
        "struct S { x: File, y: File\n"
        "    take fn first(take other: File) -> File => self.x\n"
        "}\n"
        "fn split(take t: Three) -> File => t.b\n"
        "fn f() throws(IoError) {\n"
        "    let t = Three { a: open(\"a\")?, b: open(\"b\")?, c: open(\"c\")? }\n"
        "    let got = split(take t)\n"
        "    let s = S { x: open(\"x\")?, y: open(\"y\")? }\n"
        "    let x = s.first(open(\"o\")?)\n"
        "}\n");
    EXPECT_EQ(run(made), (Events{"+a", "+b", "+c", "split", "~c", "~a", "+x", "+y", "+o", "first",
                                 "~o", "~y", "~x", "~b", "= case 0"}));
}

// The field that is moved owns nothing, but it is empty all the same: the rest is dropped by
// fields.
TEST(LowerCleanup, AMovedFieldWithNothingToCleanIsNotDroppedWithItsValue) {
    const Made made = lowered_with_fields("struct P { n: u8 }\n"
                                          "struct S { p: P, file: File }\n"
                                          "fn eat(take p: P) { }\n"
                                          "fn f(how: u8) throws(IoError) {\n"
                                          "    var s = S { p: P { n: 1 }, file: open(\"a\")? }\n"
                                          "    if how == 1 { eat(take s.p) }\n"
                                          "    if how == 2 { s.p = P { n: 2 } }\n"
                                          "}\n");
    EXPECT_EQ(run(made, {number(0)}), (Events{"+a", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {number(1)}), (Events{"+a", "eat", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {number(2)}), (Events{"+a", "~a", "= case 0"}));
}

// ----- Unpack (ADR 0056), written into a lowered graph -----

// The program lowered with the Unpack in f, which the move check accepts. The public lower writes
// its own, so it does not do for it.
[[nodiscard]] Made lowered_unpacked(std::string_view program,
                                    const std::vector<std::string_view>& names) {
    const std::string text =
        std::format("{}{}{}", kHelpers,
                    "enum Job { all(File, File, File), done }\n"
                    "fn make() -> File => make()\n"
                    "fn job() -> Job throws(IoError) {\n"
                    "    return .all(File.open(\"a\")?, File.open(\"b\")?, File.open(\"c\")?)\n"
                    "}\n",
                    program);
    Made made{.typed = analysis_fixture::type_check({{.path = "main", .text = text}},
                                                    {.keep_constants = true}),
              .lowered = {}};
    const auto& [checked, analysis] = made.typed;
    EXPECT_EQ(names_fixture::reported_of(checked, analysis.diagnostics),
              std::vector<names_fixture::Reported>{});
    const auto graphs = nex::analysis::flow::build_graphs(checked.map, checked.package,
                                                          checked.resolution, analysis);
    const nex::lower::Options options{};
    nex::lower::detail::Lowerer lowerer{checked.map, checked.package, checked.resolution, analysis,
                                        options};
    lowerer.declare_functions();
    for (const nex::analysis::flow::Graph& from : graphs.graphs) {
        const bool under_test =
            from.symbol && nex::names::symbol(checked.resolution, *from.symbol).name == "f";
        const nex::analysis::flow::Graph graph =
            under_test ? flow_fixture::with_unpack(from, names, made.typed.analysis.types) : from;
        const auto found = nex::analysis::ownership::detail::check_moves(
            graph, checked.resolution, nex::kDefaultMaxDiagnostics, {.with_drop_block = {}});
        for (const auto& violation : found.kept) {
            ADD_FAILURE() << violation.message;
        }
        lowerer.lower(graph);
    }
    auto lowered = std::move(lowerer).finish(nex::kNoDiagnosticLimit);
    if (!lowered) {
        ADD_FAILURE() << "a fault of the compiler: " << lowered.error();
        return made;
    }
    made.lowered = std::move(*lowered);
    EXPECT_EQ(reports(made), Events{});
    return made;
}

[[nodiscard]] Events three_then(Events then) {
    Events events{"job", "+a", "+b", "+c"};
    events.append_range(std::move(then));
    return events;
}

// f(early: bool), whose arm of .all binds the first and the last payload.
constexpr std::string_view kEnds{"fn f(early: bool) throws(IoError) {\n"
                                 "    match job()? {\n"
                                 "        .all(_, _, _) => {\n"
                                 "            let a: File = make()\n"
                                 "            let c: File = make()\n"
                                 "            if early {\n"
                                 "                keep(take a)\n"
                                 "                return\n"
                                 "            }\n"
                                 "            touch(c)\n"
                                 "        }\n"
                                 "        .done => {}\n"
                                 "    }\n"
                                 "}\n"};

TEST(LowerCleanup, AnUnpackCleansWhatItDoesNotBindAndTheArmCleansTheRest) {
    const Made made = lowered_unpacked(kEnds, {"a", "", "c"});
    EXPECT_EQ(run(made, {flag(false)}), three_then({"~b", "touch", "~c", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {flag(true)}), three_then({"~b", "keep", "~a", "~c", "= case 0"}));
}

TEST(LowerCleanup, WhatNoBindingTakesIsCleanedLastFirst) {
    constexpr std::string_view kArm{"fn f() throws(IoError) {\n"
                                    "    match job()? {\n"
                                    "        .all(_, _, _) => {}\n"
                                    "        .done => {}\n"
                                    "    }\n"
                                    "}\n"};
    EXPECT_EQ(run(lowered_unpacked(kArm, {"", "", ""}), {}),
              three_then({"~c", "~b", "~a", "= case 0"}));
    // The whole value, as under `_ =>`.
    EXPECT_EQ(run(lowered_unpacked(kArm, {}), {}), three_then({"~c", "~b", "~a", "= case 0"}));
}

// The IR has no payload for a part of void, so the place of such a part is that of the next one.
TEST(LowerCleanup, AnUnpackedPartOfVoidIsNotCleaned) {
    constexpr std::string_view kArm{"enum Gap { held(void, File), free }\n"
                                    "fn nothing() { }\n"
                                    "fn gap() -> Gap throws(IoError) {\n"
                                    "    return .held(nothing(), File.open(\"g\")?)\n"
                                    "}\n"
                                    "fn f() throws(IoError) {\n"
                                    "    match gap()? {\n"
                                    "        .held(_, _) => {}\n"
                                    "        .free => {}\n"
                                    "    }\n"
                                    "}\n"};
    EXPECT_EQ(run(lowered_unpacked(kArm, {"", ""}), {}),
              (Events{"gap", "nothing", "+g", "~g", "= case 0"}));
}

// ----- match take (ADR 0056, rows 17 to 23) -----

constexpr std::string_view kTaken{
    "enum Job { all(File, File, File), nest(Option<File>, File), tagged(u8, File), done }\n"
    "fn file(name: str) -> File throws(Fault) {\n"
    "    return File.open(name) catch |e| { throw .other }\n"
    "}\n"
    "fn job() -> Job throws(Fault) {\n"
    "    return .all(file(\"a\")?, file(\"b\")?, file(\"c\")?)\n"
    "}\n"
    "fn nest() -> Job throws(Fault) { return .nest(.some(file(\"s\")?), file(\"n\")?) }\n"
    "fn fail() throws(Fault) { throw .other }\n"};

// f(how: u8), which takes the job in the one way that the arms of `arms` do. Each arm is followed
// by .done and by a catch-all. job is the function that makes what is taken.
[[nodiscard]] Made taken(std::string_view pattern, std::string_view body,
                         std::string_view scrutinee = "match take j",
                         std::string_view job = "job") {
    return lowered(std::format("{}fn f(how: u8) throws(Fault) {{\n"
                               "    var j = {}()?\n"
                               "    {} {{\n"
                               "        {} => {{\n"
                               "{}\n"
                               "        }}\n"
                               "        _ => {{}}\n"
                               "    }}\n"
                               "}}\n",
                               kTaken, job, scrutinee, pattern, body));
}

// What f does before the match, and then `then`.
[[nodiscard]] Events job_then(Events then, bool nested = false) {
    Events events = nested ? Events{"nest", "file", "+s", "file", "+n"}
                           : Events{"job", "file", "+a", "file", "+b", "file", "+c"};
    events.append_range(std::move(then));
    return events;
}

struct Shape {
    std::string_view pattern;
    std::string_view use;  // of a binding, or of nothing
    Events on_entry;       // what no binding takes
    Events used;           // what `use` says
    Events at_end;         // what is held at the end of the arm
    bool nested{};         // the job is a .nest, whose first payload is a .some
};

[[nodiscard]] std::vector<Shape> shapes() {
    return {
        {.pattern = ".all(a, b, c)",
         .use = "touch(b)",
         .on_entry = {},
         .used = {"touch"},
         .at_end = {"~c", "~b", "~a"}},
        {.pattern = ".all(a, _, _)",
         .use = "touch(a)",
         .on_entry = {"~c", "~b"},
         .used = {"touch"},
         .at_end = {"~a"}},
        {.pattern = ".all(_, _, c)",
         .use = "touch(c)",
         .on_entry = {"~b", "~a"},
         .used = {"touch"},
         .at_end = {"~c"}},
        {.pattern = ".all(_, _, _)",
         .use = "",
         .on_entry = {"~c", "~b", "~a"},
         .used = {},
         .at_end = {}},
        {.pattern = "_", .use = "", .on_entry = {"~c", "~b", "~a"}, .used = {}, .at_end = {}},
        {.pattern = ".all(a, _, c)",
         .use = "keep(take c)",
         .on_entry = {"~b"},
         .used = {"keep", "~c"},
         .at_end = {"~a"}},
        {.pattern = ".nest(.some(inner), _)",
         .use = "touch(inner)",
         .on_entry = {"~n"},
         .used = {"touch"},
         .at_end = {"~s"},
         .nested = true},
        {.pattern = ".nest(_, _)",
         .use = "",
         .on_entry = {"~n", "~s"},
         .used = {},
         .at_end = {},
         .nested = true},
    };
}

// An arm leaves at its end, by return, by throw and by ?, and each payload is cleaned once: what no
// binding takes on entry, the rest at the exit, the last first.
TEST(LowerCleanup, AMatchTakeCleansEachPayloadOnceByEveryExit) {
    for (const Shape& shape : shapes()) {
        SCOPED_TRACE(shape.pattern);
        const Made made = taken(shape.pattern,
                                std::format("{}\n"
                                            "if how == 1 {{ return }}\n"
                                            "if how == 2 {{ throw .other }}\n"
                                            "if how == 3 {{ fail()? }}\n"
                                            "assert(how != 4)",
                                            shape.use),
                                "match take j", shape.nested ? "nest" : "job");
        const auto after = [&shape](Events then) {
            return job_then(std::move(then), shape.nested);
        };
        Events held = shape.on_entry;
        held.append_range(shape.used);
        Events normal = held;
        normal.append_range(shape.at_end);
        Events returned = normal;
        normal.emplace_back("= case 0");
        returned.emplace_back("= case 0");
        expect_same(run(made, {number(0)}), after(normal));
        expect_same(run(made, {number(1)}), after(returned));
        Events thrown = held;
        thrown.append_range(shape.at_end);
        thrown.emplace_back("= case 1");
        expect_same(run(made, {number(2)}), after(thrown));
        Events propagated = held;
        propagated.emplace_back("fail");
        propagated.append_range(shape.at_end);
        propagated.emplace_back("= case 1");
        expect_same(run(made, {number(3)}), after(propagated));
        // A trap cleans nothing more.
        const Events trapped = run(made, {number(4)});
        const Events before = after(held);
        ASSERT_EQ(trapped.size(), before.size() + 1) << ::testing::PrintToString(trapped);
        EXPECT_TRUE(trapped.back().starts_with("trap assertion")) << trapped.back();
        expect_same(Events(trapped.begin(), trapped.end() - 1), before);
    }
}

// An owned temporary needs no word.
TEST(LowerCleanup, AMatchOnATemporaryOwnsItsPayloads) {
    const Made made = taken(".all(_, b, _)", "touch(b)", "match job()?");
    EXPECT_EQ(run(made, {number(0)}),
              (Events{"job",   "file", "+a",   "file", "+b",   "file",    "+c", "job",
                      "file",  "+a",   "file", "+b",   "file", "+c",      "~c", "~a",
                      "touch", "~b",   "~c",   "~b",   "~a",   "= case 0"}));
}

// A Copy payload beside an owner, and payloads nested in a payload, a part with none included.
TEST(LowerCleanup, AMatchTakeUnpacksNestedAndCopyPayloads) {
    constexpr std::string_view kBody{
        "fn show(n: u8) { }\n"
        "fn made(how: u8) -> Job throws(Fault) {\n"
        "    if how == 1 { return .nest(.none, file(\"n\")?) }\n"
        "    if how == 2 { return .tagged(7, file(\"t\")?) }\n"
        "    return .nest(.some(file(\"s\")?), file(\"n\")?)\n"
        "}\n"
        "fn f(how: u8) throws(Fault) {\n"
        "    let j = made(how)?\n"
        "    match take j {\n"
        "        .nest(.some(inner), _) => { touch(inner) }\n"
        "        .nest(.none, outer) => { touch(outer) }\n"
        "        .nest(_, _) => {}\n"
        "        .tagged(n, t) => {\n            show(n)\n            touch(t)\n        }\n"
        "        _ => {}\n"
        "    }\n"
        "}\n"};
    const Made made = lowered(std::format("{}{}", kTaken, kBody));
    EXPECT_EQ(run(made, {number(0)}),
              (Events{"made", "file", "+s", "file", "+n", "~n", "touch", "~s", "= case 0"}));
    EXPECT_EQ(run(made, {number(1)}), (Events{"made", "file", "+n", "touch", "~n", "= case 0"}));
    EXPECT_EQ(run(made, {number(2)}),
              (Events{"made", "file", "+t", "show", "touch", "~t", "= case 0"}));
}

// The scrutinee is filled again and taken again on each pass.
TEST(LowerCleanup, AMatchTakeInALoopKeepsNoStateBetweenPasses) {
    const Made made = lowered(std::format("{}fn f() throws(Fault) {{\n"
                                          "    var j = job()?\n"
                                          "    for i in 0..2 {{\n"
                                          "        match take j {{\n"
                                          "            .all(_, b, _) => touch(b),\n"
                                          "            _ => {{}}\n"
                                          "        }}\n"
                                          "        j = job()?\n"
                                          "    }}\n"
                                          "}}\n",
                                          kTaken));
    Events expected = job_then({});
    for (int pass = 0; pass < 2; ++pass) {
        expected.append_range(Events{"~c", "~a", "touch", "~b"});
        expected.append_range(job_then({}));
    }
    expected.append_range(Events{"~c", "~b", "~a", "= case 0"});
    EXPECT_EQ(run(made), expected);
}

// match take of a field is a move of that field alone, and a field of an owned pattern binding can
// be moved too (ADR 0055, row 1).
TEST(LowerCleanup, AMatchTakeMovesAFieldAndABindingGivesOne) {
    const Made field = lowered(std::format("struct Holder {{ slot: Option<File>, other: File }}\n"
                                           "fn f() throws(IoError) {{\n"
                                           "    let pair = Holder {{ slot: .some(open(\"s\")?), "
                                           "other: open(\"o\")? }}\n"
                                           "    match take pair.slot {{\n"
                                           "        .some(s) => touch(s),\n"
                                           "        .none => {{}}\n"
                                           "    }}\n"
                                           "    touch(pair.other)\n"
                                           "}}\n"));
    EXPECT_EQ(run(field), (Events{"+s", "+o", "touch", "~s", "touch", "~o", "= case 0"}));
}

TEST(LowerCleanup, AFieldMovedOutOfAPatternBindingIsCleanedOnce) {
    const Made made = lowered("fn f(early: bool) throws(IoError) {\n"
                              "    let o: Option<Two> = .some(Two { x: open(\"x\")?, y: "
                              "open(\"y\")? })\n"
                              "    match take o {\n"
                              "        .some(two) => {\n"
                              "            keep(take two.x)\n"
                              "            if early { return }\n"
                              "            touch(two.y)\n"
                              "        }\n"
                              "        .none => {}\n"
                              "    }\n"
                              "}\n");
    EXPECT_EQ(run(made, {flag(false)}),
              (Events{"+x", "+y", "keep", "~x", "touch", "~y", "= case 0"}));
    EXPECT_EQ(run(made, {flag(true)}), (Events{"+x", "+y", "keep", "~x", "~y", "= case 0"}));
}

// ----- replace (ADR 0036, ADR 0055) -----

// Each value is cleaned where its owner ends, and nothing is cleaned by the call: "touch" stands
// before each cleanup of what the call took out or put in.
TEST(LowerCleanup, ReplaceCleansNothingInTheCall) {
    const Made local = lowered("fn f() throws(IoError) {\n"
                               "    var x = open(\"a\")?\n"
                               "    let n = open(\"b\")?\n"
                               "    touch(x)\n"
                               "    let old = replace(mut x, take n)\n"
                               "    touch(x)\n"
                               "}\n");
    EXPECT_EQ(run(local), (Events{"+a", "+b", "touch", "touch", "~a", "~b", "= case 0"}));
    const Made parameter =
        lowered("fn swap(mut slot: File, take fresh: File) -> File throws(IoError) {\n"
                "    return replace(mut slot, take fresh)\n"
                "}\n"
                "fn f() throws(IoError) {\n"
                "    var x = open(\"a\")?\n"
                "    let old = swap(mut x, open(\"b\")?)?\n"
                "    touch(x)\n"
                "}\n");
    EXPECT_EQ(run(parameter), (Events{"+a", "+b", "swap", "touch", "~a", "~b", "= case 0"}));
    const Made field = lowered("fn f() throws(IoError) {\n"
                               "    var t = Two { x: open(\"x\")?, y: open(\"y\")? }\n"
                               "    let old = replace(mut t.x, open(\"n\")?)\n"
                               "    touch(t.x)\n"
                               "}\n");
    EXPECT_EQ(run(field), (Events{"+x", "+y", "+n", "touch", "~x", "~y", "~n", "= case 0"}));
    const Made element = lowered("fn f() throws(IoError) {\n"
                                 "    var v: [File; 2] = [open(\"a\")?, open(\"b\")?]\n"
                                 "    let old = replace(mut v[1], open(\"n\")?)\n"
                                 "    touch(v[1])\n"
                                 "}\n");
    EXPECT_EQ(run(element), (Events{"+a", "+b", "+n", "touch", "~b", "~n", "~a", "= case 0"}));
    const Made slot = lowered("fn f() throws(IoError) {\n"
                              "    var o: Option<File> = .some(open(\"a\")?)\n"
                              "    let old = replace(mut o, .none)\n"
                              "    keep(open(\"m\")?)\n"
                              "}\n");
    EXPECT_EQ(run(slot), (Events{"+a", "+m", "keep", "~m", "~a", "= case 0"}));
}

// What is discarded is cleaned at the end of its statement, and a store of the result to the place
// cleans what the call has just put there.
TEST(LowerCleanup, TheResultOfReplaceIsATemporaryOfItsOwn) {
    const Made discarded = lowered("fn f() throws(IoError) {\n"
                                   "    var x = open(\"a\")?\n"
                                   "    _ = replace(mut x, open(\"b\")?)\n"
                                   "    touch(x)\n"
                                   "}\n");
    EXPECT_EQ(run(discarded), (Events{"+a", "+b", "~a", "touch", "~b", "= case 0"}));
    const Made stored = lowered("fn f() throws(IoError) {\n"
                                "    var x = open(\"a\")?\n"
                                "    x = replace(mut x, open(\"b\")?)\n"
                                "    touch(x)\n"
                                "}\n");
    EXPECT_EQ(run(stored), (Events{"+a", "+b", "~b", "touch", "~a", "= case 0"}));
}

TEST(LowerCleanup, AFailingSecondArgumentOfReplaceLeavesThePlaceAsItWas) {
    const Made made = lowered("fn swap(mut slot: File) throws(IoError) {\n"
                              "    _ = replace(mut slot, open(\"b\")?)\n"
                              "}\n"
                              "fn f() throws(IoError) {\n"
                              "    var x = open(\"a\")?\n"
                              "    swap(mut x)?\n"
                              "}\n");
    EXPECT_EQ(run(made, {}, failing_open(1)), (Events{"+a", "swap", "~a", "= case 1"}));
}

TEST(LowerCleanup, ReplaceChecksItsIndexBeforeTheSecondArgument) {
    const Made made = lowered("fn f(i: usize) throws(IoError) {\n"
                              "    var v: [File; 2] = [open(\"a\")?, open(\"b\")?]\n"
                              "    _ = replace(mut v[i], open(\"n\")?)\n"
                              "}\n");
    const Events events = run(made, {number(2)});
    ASSERT_EQ(events.size(), 3U) << ::testing::PrintToString(events);
    EXPECT_TRUE(events.back().starts_with("trap index")) << events.back();
}

TEST(LowerCleanup, ReplaceTakesSelfAndAFieldOfSelf) {
    const Made made =
        lowered("struct Holder { file: File\n"
                "    mut fn swap(take fresh: File) -> File => replace(mut self.file, take fresh)\n"
                "    mut fn reset(take fresh: Holder) -> Holder => replace(mut self, take fresh)\n"
                "}\n"
                "fn f() throws(IoError) {\n"
                "    var h = Holder { file: open(\"a\")? }\n"
                "    let old = h.swap(open(\"b\")?)\n"
                "    let was = h.reset(Holder { file: open(\"c\")? })\n"
                "    touch(h.file)\n"
                "}\n");
    EXPECT_EQ(run(made),
              (Events{"+a", "+b", "swap", "+c", "reset", "touch", "~b", "~a", "~c", "= case 0"}));
}

// The other field is moved or perhaps moved, and the old value is perhaps moved on: each value is
// still cleaned once.
TEST(LowerCleanup, ReplaceBesideAMovedField) {
    const Made made = lowered("fn f(how: u8) throws(IoError) {\n"
                              "    var t = Two { x: open(\"x\")?, y: open(\"y\")? }\n"
                              "    if how == 1 { keep(take t.y) }\n"
                              "    let old = replace(mut t.x, open(\"n\")?)\n"
                              "    if how == 2 { keep(take old) }\n"
                              "}\n");
    EXPECT_EQ(run(made, {number(0)}), (Events{"+x", "+y", "+n", "~x", "~y", "~n", "= case 0"}));
    EXPECT_EQ(run(made, {number(1)}),
              (Events{"+x", "+y", "keep", "~y", "+n", "~x", "~n", "= case 0"}));
    EXPECT_EQ(run(made, {number(2)}),
              (Events{"+x", "+y", "+n", "keep", "~x", "~y", "~n", "= case 0"}));
    EXPECT_EQ(run(made, {number(1)}, failing_open(2)),
              (Events{"+x", "+y", "keep", "~y", "~x", "= case 1"}));
}

// A scalar, and a constant as the second argument. The assertions are the check.
TEST(LowerCleanup, ReplaceOfACopyValue) {
    const Made made = lowered("const pair: [u8; 2] = [3, 4]\n"
                              "fn swap(mut a: u8, take b: u8) -> u8 => replace(mut a, b)\n"
                              "fn f() {\n"
                              "    var a: u8 = 1\n"
                              "    let old = swap(mut a, 2)\n"
                              "    assert(old == 1 && a == 2)\n"
                              "    let same = replace(mut a, a + 1)\n"
                              "    assert(same == 2 && a == 3)\n"
                              "    let kept = replace(mut a, a)\n"
                              "    assert(kept == 3 && a == 3)\n"
                              "    var b: [u8; 2] = [1, 2]\n"
                              "    let was = replace(mut b, pair)\n"
                              "    assert(was[0] == 1 && was[1] == 2 && b[0] == 3 && b[1] == 4)\n"
                              "}\n");
    EXPECT_EQ(run(made), (Events{"swap"}));
}

// The call inside the second argument of another, in a loop, and on one branch of two.
TEST(LowerCleanup, ReplaceNestedRepeatedAndOnABranch) {
    const Made nested = lowered("fn f() throws(IoError) {\n"
                                "    var x = open(\"x\")?\n"
                                "    var y = open(\"y\")?\n"
                                "    let old = replace(mut x, replace(mut y, open(\"n\")?))\n"
                                "    touch(x)\n"
                                "}\n");
    EXPECT_EQ(run(nested), (Events{"+x", "+y", "+n", "touch", "~x", "~n", "~y", "= case 0"}));
    const Made looped = lowered("fn f(n: u8) throws(IoError) {\n"
                                "    var x = open(\"x\")?\n"
                                "    for _ in 0..n {\n"
                                "        _ = replace(mut x, open(\"n\")?)\n"
                                "        touch(x)\n"
                                "    }\n"
                                "}\n");
    EXPECT_EQ(run(looped, {number(2)}),
              (Events{"+x", "+n", "~x", "touch", "+n", "~n", "touch", "~n", "= case 0"}));
    const Made branched = lowered("fn f(how: u8) throws(IoError) {\n"
                                  "    var x = open(\"x\")?\n"
                                  "    let n = open(\"n\")?\n"
                                  "    if how == 1 { _ = replace(mut x, take n) }\n"
                                  "    touch(x)\n"
                                  "    if how == 2 { keep(take x) }\n"
                                  "}\n");
    EXPECT_EQ(run(branched, {number(0)}), (Events{"+x", "+n", "touch", "~n", "~x", "= case 0"}));
    EXPECT_EQ(run(branched, {number(1)}), (Events{"+x", "+n", "~x", "touch", "~n", "= case 0"}));
    EXPECT_EQ(run(branched, {number(2)}),
              (Events{"+x", "+n", "touch", "keep", "~x", "~n", "= case 0"}));
}

TEST(LowerCleanup, AnArmThatLeavesInTheSecondArgumentOfReplaceLeavesThePlace) {
    const Made made = lowered("fn f(pick: Option<u8>) throws(IoError) {\n"
                              "    var x = open(\"x\")?\n"
                              "    let old = replace(mut x, match pick {\n"
                              "        .some(_) => open(\"n\")?,\n"
                              "        .none => { return },\n"
                              "    })\n"
                              "    touch(x)\n"
                              "}\n");
    EXPECT_EQ(run(made, {reference_to(store(chosen(kOptionNone)))}),
              (Events{"+x", "~x", "= case 0"}));
    EXPECT_EQ(run(made, {reference_to(store(chosen(kOptionSome, {number(1)})))}),
              (Events{"+x", "+n", "touch", "~x", "~n", "= case 0"}));
}

TEST(LowerCleanup, ReplaceReachesAnElementThroughAViewMut) {
    const Made made = lowered("fn swap(mut w: ViewMut<File>, take n: File) -> File {\n"
                              "    return replace(mut w[0], take n)\n"
                              "}\n"
                              "fn f() throws(IoError) {\n"
                              "    var v: [File; 1] = [open(\"a\")?]\n"
                              "    let old = swap(v, open(\"n\")?)\n"
                              "    touch(v[0])\n"
                              "}\n");
    EXPECT_EQ(run(made), (Events{"+a", "+n", "swap", "touch", "~a", "~n", "= case 0"}));
}

// A block of the heap is released once, where its owner ends and not in the call.
TEST(LowerCleanup, ReplaceReleasesNoBlock) {
    const Made made = lowered("fn mark() { }\n"
                              "fn f() throws(AllocError) {\n"
                              "    var v: Vec<u8> = Vec.new()\n"
                              "    v.push(1)?\n"
                              "    var n: Vec<u8> = Vec.new()\n"
                              "    n.push(2)?\n"
                              "    let old = replace(mut v, take n)\n"
                              "    mark()\n"
                              "    assert(old[0] == 1 && v[0] == 2)\n"
                              "}\n");
    EXPECT_EQ(run(made), (Events{"allocated", "allocated", "mark", "released", "~Vec", "released",
                                 "~Vec", "= case 0"}));
}

// A void value has nothing to move, but the second argument still runs.
TEST(LowerCleanup, ReplaceOfVoidRunsItsSecondArgumentAndMovesNothing) {
    const Made made = lowered("struct S { v: void }\n"
                              "fn mark() { }\n"
                              "fn last() { }\n"
                              "fn param(mut a: void, take b: void) { _ = replace(mut a, b) }\n"
                              "fn field(mut s: S) { replace(mut s.v, mark()) }\n"
                              "fn f() {\n"
                              "    var a: void = mark()\n"
                              "    let old = replace(mut a, last())\n"
                              "    param(mut a, mark())\n"
                              "    var s = S { v: mark() }\n"
                              "    field(mut s)\n"
                              "}\n");
    EXPECT_EQ(run(made), (Events{"mark", "last", "mark", "param", "mark", "field", "mark"}));
}

TEST(LowerCleanup, AProgramsOwnReplaceIsAnOrdinaryCall) {
    const Made made = lowered("fn replace(a: u8, b: u8) -> u8 => a - b\n"
                              "fn f() { assert(replace(9, 4) == 5) }\n");
    EXPECT_EQ(run(made), (Events{"replace"}));
}

// ----- The drop block of a struct (ADR 0057, rows 14, 17, 27 and 29) -----

// The programs that are lowered with their blocks.
[[nodiscard]] Made with_blocks(std::string_view program) {
    return made_one(
        std::format("struct Guard {{\n    n: u8\n    drop {{ n = 0 }}\n}}\n{}", program));
}

// The block is the only cleanup that Guard has: none of its fields needs any.
TEST(LowerCleanup, AStructWithOnlyADropBlockIsDropped) {
    struct Row {
        std::string_view body;
        std::size_t drops;
    };

    for (const auto& [body, drops] : {
             Row{.body = "fn f(take g: Guard) { }\n", .drops = 1},
             Row{.body = "fn f() { let g = Guard { n: 1 } }\n", .drops = 1},
             Row{.body = "fn f() { _ = Guard { n: 1 } }\n", .drops = 1},
             Row{.body = "fn f() -> Guard { let g = Guard { n: 1 }\n return g }\n", .drops = 0},
             Row{.body = "fn f(mut g: Guard) { g = Guard { n: 1 } }\n", .drops = 1},
             Row{.body = "fn f(g: Guard) { }\n", .drops = 0},
             Row{.body = "struct Holder { guard: Guard }\nfn f(take h: Holder) { }\n", .drops = 1},
             Row{.body = "fn f(take g: [Guard; 2]) { }\n", .drops = 1},
             Row{.body = "fn f(take g: Option<Guard>) { }\n", .drops = 1},
             Row{.body = "struct Empty { drop { } }\nfn f(take e: Empty) { }\n", .drops = 1},
         }) {
        const Made made = with_blocks(body);
        EXPECT_EQ(reports(made), Events{}) << body;
        EXPECT_EQ(count(printed(made, "main.f"), "  drop %"), drops) << body;
    }
}

TEST(LowerCleanup, AStructWithOnlyADropBlockHasAFlagWhereItMayBeMoved) {
    const Made made = with_blocks("fn keep(take g: Guard) { }\n"
                                  "fn f(take g: Guard, give: bool) {\n"
                                  "    if give { keep(take g) }\n"
                                  "}\n");
    EXPECT_EQ(reports(made), Events{});
    const std::string text = printed(made, "main.f");
    EXPECT_EQ(count(text, "  drop %0\n"), 1U) << text;
    EXPECT_EQ(count(text, "  branch "), 2U) << text;
}

// A field and its default may be called drop too, so the function has a name that no source has.
TEST(LowerCleanup, AStructNamesTheFunctionOfItsDropBlock) {
    const Made made = made_one("struct Flagged {\n"
                               "    drop: bool = true\n"
                               "    drop { drop = false }\n"
                               "}\n"
                               "struct Plain { n: u8 }\n");
    EXPECT_EQ(reports(made), Events{});
    const std::string text = nex::ir::print(made.lowered.module);
    EXPECT_TRUE(text.starts_with("struct main.Flagged { drop: bool } drop main.Flagged.{drop}\n"
                                 "struct main.Plain { n: u8 }\n"))
        << text;
    const std::string block = printed(made, "main.Flagged.{drop}");
    EXPECT_TRUE(block.starts_with("fn main.Flagged.{drop}(%0) -> void\n"
                                  "  slot %0 self: &main.Flagged\n"))
        << block;
    EXPECT_EQ(count(block, "  %0.*.drop = copy %1\n"), 1U) << block;
}

// The plan asks the analysis, and the backends ask the IR.
TEST(LowerCleanup, TheAnalysisAndTheIrAgreeOnWhatADropBlockCleans) {
    const Made made = with_blocks("struct Plain { n: u8 }\n"
                                  "struct Holder { n: u8, guard: Guard }\n"
                                  "struct Empty { drop { } }\n"
                                  "enum Case { one(u8, Guard), none }\n"
                                  "enum Flat { one(u8, Plain), none }\n"
                                  "fn f(take yes0: Guard, take yes1: Holder, take yes2: Empty,"
                                  " take yes3: [Guard; 2], take yes4: Option<Holder>,"
                                  " take yes5: Case, take yes6: [Option<Guard>; 1],"
                                  " take yes7: Vec<Guard>,"
                                  " take no0: Plain, take no1: [Plain; 2], take no2: Flat,"
                                  " no3: View<Guard>) { }\n");
    ASSERT_EQ(reports(made), Events{});
    const auto& [checked, analysis] = made.typed;
    nex::analysis::ownership::CleanupTypes types{checked.resolution, analysis};
    const nex::ir::Module& module = made.lowered.module;
    const std::vector<nex::ir::FunctionId> found = lower_fixture::functions_named(made, "main.f");
    ASSERT_EQ(found.size(), 1U);
    const std::vector<nex::ir::Slot>& slots = module.functions[found.front().index].slots;
    std::size_t asked = 0;
    for (std::uint32_t at = 0; at < checked.resolution.symbols.size(); ++at) {
        const nex::names::Symbol& symbol = checked.resolution.symbols[at];
        const std::optional<nex::analysis::TypeRef>& type = analysis.declared[at];
        const auto slot = std::ranges::find(slots, symbol.name, &nex::ir::Slot::name);
        if (symbol.kind != nex::names::SymbolKind::param || !type || slot == slots.end()) {
            continue;
        }
        const bool needed = symbol.name.starts_with("yes");
        expect_same(types.needs(*type), needed, symbol.name);
        expect_same(nex::ir::needs_cleanup(module, slot->type), needed, symbol.name);
        ++asked;
    }
    expect_same(asked, 12U);
}

// Row 17: a constant builds no struct with a block, but its type may hold one.
TEST(LowerCleanup, AConstantWhoseTypeHoldsADropBlockIsNotLowered) {
    const Made made = with_blocks("const none: Option<Guard> = .none\n"
                                  "fn peek(g: Option<Guard>) { }\n"
                                  "fn f() { peek(none) }\n");
    EXPECT_EQ(reports(made),
              Events{"NX1001 'none': a constant of type Option<Guard> is not lowered yet: a limit "
                     "of this compiler, not a rule of the language"});
}

// ----- The drop block of a struct, run (ADR 0057, rows 19 to 21 and 23 to 25) -----

// The block of a Mark opens the file of its id, so the events say which value it ran on.
constexpr std::string_view kMarks{
    "const marks: str = \"m0m1m2m3\"\n"
    "struct Mark {\n"
    "    id: usize\n"
    "    drop { let m = open(marks[id * 2..id * 2 + 2]) catch { return } }\n"
    "}\n"};

[[nodiscard]] Made with_marks(std::string_view program) {
    Made made = made_one(std::format("{}{}{}", kHelpers, kMarks, program));
    EXPECT_EQ(reports(made), Events{});
    return made;
}

// The events of a Mark of each id, in that order.
[[nodiscard]] Events marked(const std::vector<int>& ids) {
    Events events;
    for (const int id : ids) {
        events.append_range(Events{"{drop}", std::format("+m{}", id), std::format("~m{}", id)});
    }
    return events;
}

TEST(LowerCleanup, ADropBlockRunsOnceForEachValue) {
    const Made made = with_marks("fn hold(take m: Mark) { }\n"
                                 "fn f(give: bool) {\n"
                                 "    let a = Mark { id: 0 }\n"
                                 "    var b = Mark { id: 1 }\n"
                                 "    b = Mark { id: 2 }\n"
                                 "    _ = Mark { id: 3 }\n"
                                 "    if give { hold(take b) }\n"
                                 "}\n");
    EXPECT_EQ(run(made, {flag(false)}), marked({1, 3, 2, 0}));
    Events given = marked({1, 3});
    given.emplace_back("hold");
    given.append_range(marked({2, 0}));
    EXPECT_EQ(run(made, {flag(true)}), given);
}

TEST(LowerCleanup, ADropBlockRunsBeforeTheFields) {
    const Made made = with_marks("struct Pair {\n"
                                 "    first: Mark, file: File, second: Mark\n"
                                 "    drop { let m = open(\"pair\") catch { return } }\n"
                                 "}\n"
                                 "fn f() throws(IoError) {\n"
                                 "    let p = Pair { first: Mark { id: 1 }, file: open(\"f\")?,"
                                 " second: Mark { id: 2 } }\n"
                                 "}\n");
    EXPECT_EQ(run(made), (Events{"+f", "{drop}", "+pair", "~pair", "{drop}", "+m2", "~m2", "~f",
                                 "{drop}", "+m1", "~m1", "= case 0"}));
    // The struct was never built.
    EXPECT_EQ(run(made, {}, failing_open(0)), (Events{"{drop}", "+m1", "~m1", "= case 1"}));
}

TEST(LowerCleanup, TheDropBlocksOfElementsAndPayloadsRunInReverse) {
    const Made made = with_marks("enum Held { two(Mark, Mark), none }\n"
                                 "fn f() {\n"
                                 "    let a = [Mark { id: 0 }, Mark { id: 1 }]\n"
                                 "    let h = Held.two(Mark { id: 2 }, Mark { id: 3 })\n"
                                 "    let n = Held.none\n"
                                 "}\n");
    EXPECT_EQ(run(made), marked({3, 2, 1, 0}));
}

TEST(LowerCleanup, AVecRunsTheDropBlocksOfWhatItCleans) {
    const Made made = with_marks("fn f() throws(AllocError) {\n"
                                 "    var v: Vec<Mark> = Vec.new()\n"
                                 "    v.push(Mark { id: 0 })?\n"
                                 "    v.push(Mark { id: 1 })?\n"
                                 "    v.clear()\n"
                                 "    v.push(Mark { id: 2 })?\n"
                                 "}\n");
    Events whole{"allocated", "allocated", "released"};
    whole.append_range(marked({1, 0, 2}));
    whole.append_range(Events{"released", "~Vec", "= case 0"});
    EXPECT_EQ(run(made), whole);
    // The push cleans up what it took, before the Vec is.
    Events failed{"allocated"};
    failed.append_range(marked({1, 0}));
    failed.append_range(Events{"released", "~Vec", "= case 1"});
    EXPECT_EQ(run(made, {}, {.failing_allocations = {1}}), failed);
}

TEST(LowerCleanup, WhatADropBlockStoresIsCleanedAfterIt) {
    const Made made = with_marks("struct Holder {\n"
                                 "    file: File\n"
                                 "    drop { file = open(\"new\") catch { return } }\n"
                                 "}\n"
                                 "fn f(take h: Holder) { }\n");
    EXPECT_EQ(run(made, {parts({file(0, "old")})}), (Events{"{drop}", "+new", "~old", "~new"}));
    EXPECT_EQ(run(made, {parts({file(0, "old")})}, failing_open(0)), (Events{"{drop}", "~old"}));
}

TEST(LowerCleanup, ATrapInADropBlockEndsTheRun) {
    const Made made = with_marks("struct Bad {\n"
                                 "    file: File, n: u8\n"
                                 "    drop { n = n - 1 }\n"
                                 "}\n"
                                 "fn f(take b: Bad) { let m = Mark { id: 1 } }\n");
    Events trapped = marked({1});
    trapped.append_range(Events{"{drop}", "trap overflow at 'n - 1'"});
    EXPECT_EQ(run(made, {parts({file(0, "a"), number(0)})}), trapped);
}

// A default that cleans a value runs its block, whatever cleans it. Where the block uses a constant
// that leaves out that default, it would never end.
TEST(LowerCleanup, ADefaultThatNeedsItselfThroughADropBlockIsNotLowered) {
    constexpr std::string_view kProgram{"struct C { a: u8, n: u8 = helper() }\n"
                                        "const k = C { a: 1 }\n"
                                        "struct Guard {\n"
                                        "    n: u8\n"
                                        "    drop { n = k.n }\n"
                                        "}\n"
                                        "struct Plain { n: u8 }\n"
                                        "struct Holder { one: Plain, two: Option<[Guard; 1]> }\n"};
    // No value of spin is cleaned where a scope ends.
    constexpr std::string_view kSpin{"fn helper() -> u8 { return spin(Vec.new()) }\n"
                                     "fn spin(take v: Vec<Guard>) -> u8 {\n"
                                     "    var w = v\n"};
    constexpr std::string_view kDiscarded{
        "fn helper() -> u8 {\n    _ = made()\n    return 2\n}\n"
        "fn made() -> Holder { return Holder { one: Plain { n: 1 }, two: .none } }\n"};
    for (const std::string_view rest : std::initializer_list<std::string_view>{
             "fn helper() -> u8 {\n    let g = Guard { n: 1 }\n    return 2\n}\n",
             kDiscarded,
             "fn helper() -> u8 {\n    let v: Vec<Holder> = Vec.new()\n    return 2\n}\n",
             "    w.clear()\n    return spin(take w)\n}\n",
             "    w.push(Guard { n: 1 }) catch { }\n    return spin(take w)\n}\n",
             "    w.insert(0, Guard { n: 1 }) catch { }\n    return spin(take w)\n}\n",
         }) {
        const Made made =
            made_one(std::format("{}{}{}", kProgram, rest.starts_with("fn") ? "" : kSpin, rest));
        EXPECT_EQ(reports(made),
                  Events{"NX1001 'k.n': a constant whose omitted default uses the same constant is "
                         "not lowered yet: a limit of this compiler, not a rule of the language"})
            << rest;
    }
    // One that cleans only what has no such block is called from it.
    for (const std::string_view rest : {
             "fn helper() -> u8 {\n    let p = Plain { n: 1 }\n    return 2\n}\n",
             "fn helper() -> u8 {\n    let v: Vec<Plain> = Vec.new()\n    return 2\n}\n",
             "struct Other { drop { } }\n"
             "fn helper() -> u8 {\n    let o = Other { }\n    return 2\n}\n",
         }) {
        EXPECT_EQ(reports(made_one(std::format("{}{}", kProgram, rest))), Events{}) << rest;
    }
}

// Each place where a value is cleaned, by each way out (ADR 0057, rows 20 to 23): one run of the
// block of each value, by its last owner. NativeAgree runs the same list.
TEST(LowerCleanup, ADropBlockRunsOnceInEachPlaceByEachExit) {
    const std::vector<drop_block_matrix::Run> runs = drop_block_matrix::runs();
    Made made;
    std::string_view lowered_program;
    for (const drop_block_matrix::Run& one : runs) {
        if (one.program != lowered_program) {
            made = lowered(one.program);
            lowered_program = one.program;
        }
        const Outcome outcome = lower_fixture::run(
            made, "main.f", {number(one.how)}, {.failing_allocations = one.failing_allocations});
        Events events;
        for (const Event& event : outcome.events) {
            if (event.kind != EventKind::vec_cleaned) {
                events.push_back(nex::ir::eval::to_string(event));
            }
        }
        expect_same(events, one.events, one.name);
        const auto* end = std::get_if<Value>(&outcome.end);
        ASSERT_NE(end, nullptr) << one.name << ": " << lower_fixture::end_of(made, outcome);
        expect_same(*end,
                    one.end == drop_block_matrix::kDone ? chosen(kResultOk)
                                                        : chosen(kResultErr, {chosen(1)}),
                    one.name);
    }
    expect_same(runs.size(), 303U);
}

// An error is a value like any other: the block runs where it is handled, and not where it is
// passed on.
TEST(LowerCleanup, AnErrorWithADropBlockIsCleanedWhereItIsHandled) {
    const Made made = lowered("struct Refused {\n"
                              "    id: usize\n"
                              "    drop { let m = open(\"refused\") catch { return } }\n"
                              "}\n"
                              "fn ask() throws(Refused) { throw Refused { id: 1 } }\n"
                              "fn pass_on() throws(Refused) { ask()? }\n"
                              "fn f(how: u8) throws(Refused) {\n"
                              "    if how == 0 { pass_on()? }\n"
                              "    if how == 1 { ask() catch { } }\n"
                              "    if how == 2 { ask() catch |e| { return } }\n"
                              "    if how == 3 { _ = ask() }\n"
                              "}\n");
    EXPECT_EQ(run(made, {number(0)}), (Events{"pass_on", "ask", "= case 1"}));
    for (const std::uint64_t how : {1U, 2U, 3U}) {
        EXPECT_EQ(run(made, {number(how)}),
                  (Events{"ask", "{drop}", "+refused", "~refused", "= case 0"}))
            << how;
    }
}

// The failure of a test takes the error, whose block runs before the failure is recorded.
TEST(LowerCleanup, AFailedTestRunsTheDropBlockOfItsError) {
    const Made made = with_marks("fn refuse() throws(Mark) { throw Mark { id: 1 } }\n"
                                 "test \"t\" { refuse()? }\n");
    const Outcome outcome = lower_fixture::run(made, "\"t\"", {});
    EXPECT_EQ(events_of(made, outcome),
              (Events{"\"t\"", "refuse", "{drop}", "+m1", "~m1", "failed"}));
}

TEST(LowerCleanup, ADropBlockOfAnotherModuleRuns) {
    const Made made =
        lower_fixture::made({{.path = "main",
                              .text = "import guards.{Guard, make}\n"
                                      "struct Holder { guard: Guard }\n"
                                      "fn f() {\n"
                                      "    let g = make()\n"
                                      "    let h = Holder { guard: make() }\n"
                                      "}\n"},
                             {.path = "guards",
                              .text = "pub struct Guard { n: u8, drop { ran() } }\n"
                                      "pub fn make() -> Guard { return Guard { n: 1 } }\n"
                                      "fn ran() { }\n"}});
    EXPECT_EQ(reports(made), Events{});
    EXPECT_EQ(run(made), (Events{"make", "make", "{drop}", "ran", "{drop}", "ran"}));
}

TEST(LowerCleanup, ADropBlockMayMakeAValueOfItsOwnType) {
    const Made made =
        with_marks("struct Again {\n"
                   "    left: u8\n"
                   "    drop { if left > 0 { let next = Again { left: left - 1 } } }\n"
                   "}\n"
                   "fn f(take a: Again) { }\n");
    EXPECT_EQ(run(made, {parts({number(2)})}), (Events{"{drop}", "{drop}", "{drop}"}));
}

// ----- What is not lowered -----

// Each use of such a constant is a value of its own, also where the constant owns nothing.
TEST(LowerCleanup, AConstantWithCleanupIsNotLowered) {
    const Made made = made_one(std::format("{}const empty: Option<File> = .none\n"
                                           "const plain: Option<u8> = .none\n"
                                           "fn peek(o: Option<File>) {{ }}\n"
                                           "fn a() {{ peek(empty) }}\n"
                                           "fn b() -> Option<File> {{ return .none }}\n"
                                           "fn c() -> Option<u8> {{ return plain }}\n",
                                           kHelpers));
    EXPECT_EQ(reports(made),
              Events{"NX1001 'empty': a constant of type Option<File> is not lowered yet: a limit "
                     "of this compiler, not a rule of the language"});
    EXPECT_EQ(events_of(made, lower_fixture::run(made, "main.b", {})), (Events{"b", "= case 1"}));
}

// An instance of a generic struct has no IR, also where a field of it is moved and the one beside
// it has nothing to clean: a report and no fault.
TEST(LowerCleanup, AMovedFieldOfAGenericStructIsNotLowered) {
    const Made made = made_one(std::format("{}struct Shelf<T> {{ item: T, other: File }}\n"
                                           "fn local(take a: File) {{\n"
                                           "    let s: Shelf<u8> = Shelf {{ item: 7, other: a }}\n"
                                           "    keep(take s.other)\n"
                                           "}}\n"
                                           "fn parameter(take s: Shelf<u8>, how: u8) {{\n"
                                           "    if how == 1 {{ keep(take s.other) }}\n"
                                           "}}\n",
                                           kHelpers));
    constexpr std::string_view kSaid{
        "a value of type Shelf<u8> is not lowered yet: a limit of this "
        "compiler, not a rule of the language"};
    EXPECT_EQ(reports(made),
              (Events{std::format("NX1001 's': {}", kSaid), std::format("NX1001 's': {}", kSaid)}));
}

// ----- Plain match on a place (ADR 0056, rows 1, 17 and 24) -----

// The binding is a reference to the payload. Nothing leaves the scrutinee, so its owner cleans it
// once, whichever way the arm is left.
TEST(LowerCleanup, AMatchOnAPlaceLendsItsPayloads) {
    const Made made = lowered(std::format("{}fn f(how: u8) throws(Fault) {{\n"
                                          "    let j = job()?\n"
                                          "    match j {{\n"
                                          "        .all(a, _, c) => {{\n"
                                          "            look(a, c)\n"
                                          "            if how == 1 {{ return }}\n"
                                          "            if how == 2 {{ throw .other }}\n"
                                          "            if how == 3 {{ fail()? }}\n"
                                          "            assert(how != 4)\n"
                                          "            touch(a)\n"
                                          "        }}\n"
                                          "        _ => {{}}\n"
                                          "    }}\n"
                                          "    seen(j)\n"
                                          "}}\n"
                                          "fn seen(j: Job) {{ }}\n",
                                          kTaken));
    const auto after = [](Events then) {
        Events events = job_then({"look"});
        events.append_range(std::move(then));
        return events;
    };
    EXPECT_EQ(run(made, {number(0)}), after({"touch", "seen", "~c", "~b", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {number(1)}), after({"~c", "~b", "~a", "= case 0"}));
    EXPECT_EQ(run(made, {number(2)}), after({"~c", "~b", "~a", "= case 1"}));
    EXPECT_EQ(run(made, {number(3)}), after({"fail", "~c", "~b", "~a", "= case 1"}));
    const Events trapped = run(made, {number(4)});
    ASSERT_EQ(trapped.size(), after({}).size() + 1);
    EXPECT_TRUE(trapped.back().starts_with("trap assertion")) << trapped.back();
}

// A payload of a payload and a Copy one beside an owner. Once its bindings are used the scrutinee
// may be given a new value, which cleans the old one.
TEST(LowerCleanup, AMatchOnAPlaceKeepsNoLoanBetweenPasses) {
    const Made made = lowered(std::format("{}fn show(n: u8) {{ }}\n"
                                          "fn f() throws(Fault) {{\n"
                                          "    var j = job()?\n"
                                          "    for i in 0..3 {{\n"
                                          "        match j {{\n"
                                          "            .all(_, b, _) => {{\n"
                                          "                touch(b)\n"
                                          "                j = nest()?\n"
                                          "            }}\n"
                                          "            .nest(.some(s), n) => {{\n"
                                          "                look(s, n)\n"
                                          "                j = .tagged(7, file(\"t\")?)\n"
                                          "            }}\n"
                                          "            .tagged(n, t) => {{\n"
                                          "                show(n)\n"
                                          "                touch(t)\n"
                                          "            }}\n"
                                          "            _ => {{}}\n"
                                          "        }}\n"
                                          "    }}\n"
                                          "}}\n",
                                          kTaken));
    EXPECT_EQ(run(made),
              job_then({"touch", "nest", "file", "+s", "file", "+n", "~c", "~b", "~a", "look",
                        "file", "+t", "~n", "~s", "show", "touch", "~t", "= case 0"}));
}

// The owner may be moved on once the bindings are used, and a temporary that is matched in part
// ends with its statement.
TEST(LowerCleanup, WhatIsMatchedIsCleanedByItsOwnerAlone) {
    const Made made =
        lowered("struct Holder { slot: Option<File>, other: File }\n"
                "fn holder() -> Holder throws(IoError) {\n"
                "    return Holder { slot: .some(open(\"s\")?), other: open(\"o\")? }\n"
                "}\n"
                "fn eat(take o: Option<File>) { }\n"
                "fn f() throws(IoError) {\n"
                "    let h = holder()?\n"
                "    match h.slot {\n"
                "        .some(s) => {\n"
                "            touch(s)\n"
                "            eat(take h.slot)\n"
                "        }\n"
                "        .none => {}\n"
                "    }\n"
                "    match holder()?.slot {\n"
                "        .some(s) => touch(s)\n"
                "        .none => {}\n"
                "    }\n"
                "    touch(h.other)\n"
                "}\n");
    EXPECT_EQ(run(made), (Events{"holder", "+s", "+o", "touch", "eat", "~s", "holder", "+s", "+o",
                                 "touch", "~o", "~s", "touch", "~o", "= case 0"}));
}

// ----- match mut (ADR 0056, rows 2 and 17; ADR 0055, row 27) -----

// A store to a binding cleans the payload that was there, once the new one is made, and the arm
// cleans nothing. The owner cleans what is there last, whichever way the arm is left.
TEST(LowerCleanup, AStoreThroughAMatchMutCleansTheOldPayloadOnce) {
    const Made made = lowered(std::format("{}fn f(how: u8) throws(Fault) {{\n"
                                          "    var j = job()?\n"
                                          "    match mut j {{\n"
                                          "        .all(a, _, c) => {{\n"
                                          "            a = file(\"x\")?\n"
                                          "            if how == 1 {{ return }}\n"
                                          "            if how == 2 {{ throw .other }}\n"
                                          "            if how == 3 {{ fail()? }}\n"
                                          "            assert(how != 4)\n"
                                          "            c = file(\"y\")?\n"
                                          "            a = file(\"z\")?\n"
                                          "        }}\n"
                                          "        _ => {{}}\n"
                                          "    }}\n"
                                          "    seen(j)\n"
                                          "}}\n"
                                          "fn seen(j: Job) {{ }}\n",
                                          kTaken));
    const auto after = [](Events then) {
        Events events = job_then({"file", "+x", "~a"});
        events.append_range(std::move(then));
        return events;
    };
    expect_same(run(made, {number(0)}), after({"file", "+y", "~c", "file", "+z", "~x", "seen", "~y",
                                               "~b", "~z", "= case 0"}));
    expect_same(run(made, {number(1)}), after({"~c", "~b", "~x", "= case 0"}));
    expect_same(run(made, {number(2)}), after({"~c", "~b", "~x", "= case 1"}));
    expect_same(run(made, {number(3)}), after({"fail", "~c", "~b", "~x", "= case 1"}));
    const Events trapped = run(made, {number(4)});
    ASSERT_EQ(trapped.size(), after({}).size() + 1);
    EXPECT_TRUE(trapped.back().starts_with("trap assertion")) << trapped.back();
    // A right side that fails leaves the payload as it was.
    expect_same(run(made, {number(0)}, failing_open(3)),
                job_then({"file", "~c", "~b", "~a", "= case 1"}));
    expect_same(run(made, {number(0)}, failing_open(4)),
                after({"file", "~c", "~b", "~x", "= case 1"}));
}

// Payloads of payloads, a match inside an arm, and a payload that is itself an Option, in a loop.
TEST(LowerCleanup, AMatchMutInALoopKeepsNoStateBetweenPasses) {
    const Made made =
        lowered(std::format("{}fn f() throws(Fault) {{\n"
                            "    var j = nest()?\n"
                            "    for i in 0..3 {{\n"
                            "        match mut j {{\n"
                            "            .nest(.some(s), _) => {{\n"
                            "                s = file(\"p\")?\n"
                            "                match mut j {{\n"
                            "                    .nest(slot, _) => {{ slot = .none }}\n"
                            "                    _ => {{}}\n"
                            "                }}\n"
                            "            }}\n"
                            "            .nest(slot, n) => {{\n"
                            "                slot = .some(file(\"r\")?)\n"
                            "                match mut slot {{\n"
                            "                    .some(r) => touch(r)\n"
                            "                    .none => {{}}\n"
                            "                }}\n"
                            "                n = file(\"q\")?\n"
                            "            }}\n"
                            "            _ => {{}}\n"
                            "        }}\n"
                            "    }}\n"
                            "}}\n",
                            kTaken));
    EXPECT_EQ(run(made), job_then({"file", "+p", "~s", "~p", "file", "+r", "touch", "file", "+q",
                                   "~n", "file", "+p", "~r", "~p", "~q", "= case 0"},
                                  true));
}

// `replace` takes a payload out and cleans nothing, here and in a function that is passed the
// binding. What it gives may go into another binding, whose old value is then cleaned.
TEST(LowerCleanup, ReplaceOfAPayloadThatIsLentToEdit) {
    const Made made = lowered(std::format("{}fn swap(mut slot: File, take n: File) -> File {{\n"
                                          "    return replace(mut slot, take n)\n"
                                          "}}\n"
                                          "fn f() throws(Fault) {{\n"
                                          "    var j = job()?\n"
                                          "    match mut j {{\n"
                                          "        .all(a, b, _) => {{\n"
                                          "            let old = replace(mut a, file(\"x\")?)\n"
                                          "            touch(a)\n"
                                          "            keep(swap(mut b, file(\"y\")?))\n"
                                          "            b = old\n"
                                          "        }}\n"
                                          "        _ => {{}}\n"
                                          "    }}\n"
                                          "}}\n",
                                          kTaken));
    EXPECT_EQ(run(made), job_then({"file", "+x", "touch", "file", "+y", "swap", "keep", "~b", "~y",
                                   "~c", "~a", "~x", "= case 0"}));
}

// What is matched may be a field, a `mut` parameter, or an element behind a ViewMut, and a store
// may be to a field of the payload. Each is seen after the match, by the one who owns it.
TEST(LowerCleanup, AMatchMutReachesAFieldAnElementAndAParameter) {
    const Made made =
        lowered(std::format("{}struct Shelf {{ pair: Option<Two>, n: u8 }}\n"
                            "fn change(mut s: Shelf, mut w: ViewMut<Option<File>>)"
                            " throws(Fault) {{\n"
                            "    match mut s.pair {{\n"
                            "        .some(t) => {{\n"
                            "            t.x = file(\"x2\")?\n"
                            "            s.n = 1\n"
                            "        }}\n"
                            "        .none => {{}}\n"
                            "    }}\n"
                            "    match mut w[1] {{\n"
                            "        .some(g) => {{ g = file(\"g2\")? }}\n"
                            "        .none => {{}}\n"
                            "    }}\n"
                            "}}\n"
                            "fn f() throws(Fault) {{\n"
                            "    var s = Shelf {{ pair: .some(Two {{ x: file(\"x\")?, "
                            "y: file(\"y\")? }}), n: 0 }}\n"
                            "    var w: [Option<File>; 2] = [.none, .some(file(\"g\")?)]\n"
                            "    change(mut s, mut w)?\n"
                            "    assert(s.n == 1)\n"
                            "}}\n",
                            kTaken));
    EXPECT_EQ(run(made), (Events{"file", "+x", "file", "+y", "file", "+g", "change", "file", "+x2",
                                 "~x", "file", "+g2", "~g", "~g2", "~y", "~x2", "= case 0"}));
}

}  // namespace
