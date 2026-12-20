// The lowering of match, ?, catch, throw and test blocks: each golden and each trace is written
// from its source by hand, and every lowered graph verifies (flow_fixture::lowered).
#include "flow_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using flow_fixture::block_lines;
using flow_fixture::Lowered;
using flow_fixture::printed;
using flow_fixture::trace;

using Events = std::vector<std::string>;

// The graphs of one module "main".
[[nodiscard]] Lowered lowered_main(std::string text) {
    return flow_fixture::lowered({{.path = "main", .text = std::move(text)}});
}

TEST(FlowHandling, QuestionMarkAndEarlyReturn) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "fn check(n: usize) -> usize throws(E) { return n }\n"
                                      "fn run(n: usize) throws(E) {\n"
                                      "    if n == 0 { return }\n"
                                      "    let m = check(n)?\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "run"), "fn main.run\n"
                                    "  param n: usize\n"
                                    "  local $ret: Result<void, E>\n"
                                    "  local m: usize\n"
                                    "b0:\n"
                                    "  %1: usize = copy n\n"
                                    "  %2: usize = const 0\n"
                                    "  %3: bool = eq %1, %2\n"
                                    "  branch %3 -> b1 [%1 == %2], b2 [%1 != %2]\n"
                                    "b1:\n"
                                    "  init $ret = .ok\n"
                                    "  jump c1\n"
                                    "b2:\n"
                                    "  begin m\n"
                                    "  %4: usize = copy n\n"
                                    "  %5: Result<usize, E> = call main.check(%4)\n"
                                    "  case %5 .ok -> b3, b4\n"
                                    "b3:\n"
                                    "  %6: usize = copy %5.ok\n"
                                    "  init m = %6\n"
                                    "  init $ret = .ok\n"
                                    "  jump c2\n"
                                    "b4:\n"
                                    "  %7: E = copy %5.err\n"
                                    "  init $ret = .err(%7)\n"
                                    "  jump c2\n"
                                    "c1:\n"
                                    "  return\n"
                                    "c2:\n"
                                    "  end-scope m\n"
                                    "  jump c1\n");
}

// The payload leaves the Result for a temporary and enters the binding; the Result then ends with
// nothing in it.
TEST(FlowHandling, OwnershipLeavesAResultPayloadForABinding) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "struct Holder { buf: Buffer<u8> }\n"
                                      "fn open() -> Holder throws(E) => open()?\n"
                                      "fn keep(take h: Holder) {}\n"
                                      "fn run() throws(E) {\n"
                                      "    let h = open()?\n"
                                      "    keep(h)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "run"), "fn main.run\n"
                                    "  local $ret: Result<void, E>\n"
                                    "  local h: Holder\n"
                                    "b0:\n"
                                    "  begin h\n"
                                    "  begin %1\n"
                                    "  %1: Result<Holder, E> = call main.open()\n"
                                    "  case %1 .ok -> b1, b2\n"
                                    "b1:\n"
                                    "  begin %2\n"
                                    "  %2: Holder = move %1.ok\n"
                                    "  init h = %2\n"
                                    "  end-scope %2\n"
                                    "  end-scope %1\n"
                                    "  begin %4\n"
                                    "  %4: Holder = move h\n"
                                    "  call main.keep(take %4)\n"
                                    "  end-scope %4\n"
                                    "  init $ret = .ok\n"
                                    "  jump c2\n"
                                    "b2:\n"
                                    "  %3: E = copy %1.err\n"
                                    "  init $ret = .err(%3)\n"
                                    "  jump c3\n"
                                    "c1:\n"
                                    "  return\n"
                                    "c2:\n"
                                    "  end-scope h\n"
                                    "  jump c1\n"
                                    "c3:\n"
                                    "  end-scope %1\n"
                                    "  jump c2\n");
    EXPECT_EQ(trace(made, "run", {true}),
              (Events{"call main.open", "write h", "consume %2", "end %2", "end %1",
                      "call main.keep", "consume %4", "end %4", "write $ret", "end h"}));
    EXPECT_EQ(trace(made, "run", {false}),
              (Events{"call main.open", "write $ret", "consume %3", "end %1", "end h"}));
}

constexpr std::string_view kGrades{"enum Grade { fine, worse(u8) }\n"
                                   "fn show(n: u8) {}\n"
                                   "fn one() {}\n"
                                   "fn two() {}\n"};

// The tests of a pattern are one level after another, a failed one goes to the next arm, and what
// the arm binds is begun once all of them have passed.
TEST(FlowHandling, MatchArmsInOrder) {
    const Lowered made = lowered_main(std::string{kGrades} + "fn f(o: Option<Grade>) -> u8 {\n"
                                                             "    return match o {\n"
                                                             "        .some(.worse(x)) => x,\n"
                                                             "        .some(.fine) => 1,\n"
                                                             "        .none => 2,\n"
                                                             "    }\n"
                                                             "}\n");
    const std::string graph{"fn main.f\n"
                            "  param o: Option<Grade>\n"
                            "  local $ret: u8\n"
                            "  local $1: u8\n"
                            "  local x: u8\n"
                            "b0:\n"
                            "  %1: Option<Grade> = borrow read o\n"
                            "  begin $1\n"
                            "  case %1 .some -> b3, b2\n"
                            "b1:\n"
                            "  %6: u8 = copy $1\n"
                            "  init $ret = %6\n"
                            "  jump c2\n"
                            "b2:\n"
                            "  case %1 .some -> b6, b5\n"
                            "b3:\n"
                            "  case %1.some .worse -> b4, b2\n"
                            "b4:\n"
                            "  begin x\n"
                            "  %2: u8 = copy %1.some.worse.0\n"
                            "  init x = %2\n"
                            "  %3: u8 = copy x\n"
                            "  init $1 = %3\n"
                            "  end-scope x\n"
                            "  jump b1\n"
                            "b5:\n"
                            "  case %1 .none -> b9, b8\n"
                            "b6:\n"
                            "  case %1.some .fine -> b7, b5\n"
                            "b7:\n"
                            "  %4: u8 = const 1\n"
                            "  init $1 = %4\n"
                            "  jump b1\n"
                            "b8:\n"
                            "  unreachable\n"
                            "b9:\n"
                            "  %5: u8 = const 2\n"
                            "  init $1 = %5\n"
                            "  jump b1\n"
                            "c1:\n"
                            "  return\n"
                            "c2:\n"
                            "  end-scope $1\n"
                            "  jump c1\n"};
    EXPECT_EQ(printed(made, "f"), graph);
    // The body, the return, the match, o, the patterns (3, 2 and 1) and the three bodies.
    EXPECT_EQ(printed(made, "f", {.spans = false, .work = true}),
              graph + "work: nodes 13, blocks 12, instructions 15, temporaries 6\nuses: none\n");
}

TEST(FlowHandling, TracesOfAMatch) {
    const Lowered made =
        lowered_main(std::string{kGrades} + "fn f(o: Option<Grade>) {\n"
                                            "    match o {\n"
                                            "        .some(.worse(x)) => show(x),\n"
                                            "        .some(.fine) => one(),\n"
                                            "        .none => two(),\n"
                                            "    }\n"
                                            "}\n");
    EXPECT_EQ(trace(made, "f", {true, true}),
              (Events{"write x", "consume %2", "call main.show", "end x"}));
    EXPECT_EQ(trace(made, "f", {true, false, true, true}), Events{"call main.one"});
    EXPECT_EQ(trace(made, "f", {true, false, false, true}), Events{"call main.two"});
    EXPECT_EQ(trace(made, "f", {false, false, true}), Events{"call main.two"});
    EXPECT_EQ(trace(made, "f", {false, false, false}), Events{});
}

TEST(FlowHandling, AnUnreachedArmHasNoIncomingEdge) {
    const Lowered made = lowered_main("fn f(o: Option<u8>) -> u8 {\n"
                                      "    return match o {\n"
                                      "        _ => 1,\n"
                                      "        .some(x) => x,\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param o: Option<u8>\n"
                                  "  local $ret: u8\n"
                                  "  local $1: u8\n"
                                  "  local x: u8\n"
                                  "b0:\n"
                                  "  %1: Option<u8> = copy o\n"
                                  "  begin $1\n"
                                  "  jump b2\n"
                                  "b1:\n"
                                  "  %5: u8 = copy $1\n"
                                  "  init $ret = %5\n"
                                  "  jump c2\n"
                                  "b2:\n"
                                  "  %2: u8 = const 1\n"
                                  "  init $1 = %2\n"
                                  "  jump b1\n"
                                  "b3: (unreached)\n"
                                  "  begin x\n"
                                  "  %3: u8 = copy %1.some\n"
                                  "  init x = %3\n"
                                  "  %4: u8 = copy x\n"
                                  "  init $1 = %4\n"
                                  "  end-scope x\n"
                                  "  jump b1\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope $1\n"
                                  "  jump c1\n");
}

TEST(FlowHandling, AnUnreachedArmWithAnExitVerifies) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "fn check() throws(E) {}\n"
                                      "fn f(o: Option<u8>) throws(E) {\n"
                                      "    match o {\n"
                                      "        _ => {},\n"
                                      "        .some(_) => check()?,\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param o: Option<u8>\n"
                                  "  local $ret: Result<void, E>\n"
                                  "b0:\n"
                                  "  %1: Option<u8> = copy o\n"
                                  "  jump b2\n"
                                  "b1:\n"
                                  "  init $ret = .ok\n"
                                  "  jump c1\n"
                                  "b2:\n"
                                  "  jump b1\n"
                                  "b3: (unreached)\n"
                                  "  %2: Result<void, E> = call main.check()\n"
                                  "  case %2 .ok -> b4, b5\n"
                                  "b4: (unreached)\n"
                                  "  jump b1\n"
                                  "b5: (unreached)\n"
                                  "  %3: E = copy %2.err\n"
                                  "  init $ret = .err(%3)\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

TEST(FlowHandling, CatchJoinsUnlessTheHandlerLeaves) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "fn f() -> u8 throws(E) => 1\n"
                                      "fn g(e: E) -> u8 => 2\n"
                                      "fn joins() -> u8 => f() catch |e| g(e)\n"
                                      "fn leaves() -> u8 {\n"
                                      "    let v = f() catch {\n"
                                      "        return 0\n"
                                      "    }\n"
                                      "    return v\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "joins"), "fn main.joins\n"
                                      "  local $ret: u8\n"
                                      "  local $1: u8\n"
                                      "  local e: E\n"
                                      "b0:\n"
                                      "  %1: Result<u8, E> = call main.f()\n"
                                      "  begin $1\n"
                                      "  case %1 .ok -> b1, b2\n"
                                      "b1:\n"
                                      "  %2: u8 = copy %1.ok\n"
                                      "  init $1 = %2\n"
                                      "  jump b3\n"
                                      "b2:\n"
                                      "  begin e\n"
                                      "  %3: E = copy %1.err\n"
                                      "  init e = %3\n"
                                      "  %4: E = copy e\n"
                                      "  %5: u8 = call main.g(%4)\n"
                                      "  init $1 = %5\n"
                                      "  end-scope e\n"
                                      "  jump b3\n"
                                      "b3:\n"
                                      "  %6: u8 = copy $1\n"
                                      "  init $ret = %6\n"
                                      "  jump c2\n"
                                      "c1:\n"
                                      "  return\n"
                                      "c2:\n"
                                      "  end-scope $1\n"
                                      "  jump c1\n");
    EXPECT_EQ(printed(made, "leaves"), "fn main.leaves\n"
                                       "  local $ret: u8\n"
                                       "  local v: u8\n"
                                       "  local $1: u8\n"
                                       "b0:\n"
                                       "  begin v\n"
                                       "  %1: Result<u8, E> = call main.f()\n"
                                       "  begin $1\n"
                                       "  case %1 .ok -> b1, b2\n"
                                       "b1:\n"
                                       "  %2: u8 = copy %1.ok\n"
                                       "  init $1 = %2\n"
                                       "  jump b3\n"
                                       "b2:\n"
                                       "  %3: u8 = const 0\n"
                                       "  init $ret = %3\n"
                                       "  jump c3\n"
                                       "b3:\n"
                                       "  %4: u8 = copy $1\n"
                                       "  init v = %4\n"
                                       "  end-scope $1\n"
                                       "  %5: u8 = copy v\n"
                                       "  init $ret = %5\n"
                                       "  jump c2\n"
                                       "c1:\n"
                                       "  return\n"
                                       "c2:\n"
                                       "  end-scope v\n"
                                       "  jump c1\n"
                                       "c3:\n"
                                       "  end-scope $1\n"
                                       "  jump c2\n");
}

// The ? of the first arm leaves before the second arm makes its temporary, which was begun before
// the branch all the same, so the chain ends it.
TEST(FlowHandling, AnExitInAnArmSeesTemporariesOfLaterArms) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "enum K { a, b }\n"
                                      "fn f() -> Buffer<u8> throws(E) => f()?\n"
                                      "fn make() -> Buffer<u8> => make()\n"
                                      "fn run(k: K) throws(E) {\n"
                                      "    let x = match k {\n"
                                      "        .a => f()?,\n"
                                      "        .b => make(),\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "run"), "fn main.run\n"
                                    "  param k: K\n"
                                    "  local $ret: Result<void, E>\n"
                                    "  local x: Buffer<u8>\n"
                                    "  local $1: Buffer<u8>\n"
                                    "b0:\n"
                                    "  begin x\n"
                                    "  %1: K = copy k\n"
                                    "  begin $1\n"
                                    "  begin %2\n"
                                    "  begin %3\n"
                                    "  begin %5\n"
                                    "  case %1 .a -> b3, b2\n"
                                    "b1:\n"
                                    "  begin %6\n"
                                    "  %6: Buffer<u8> = move $1\n"
                                    "  init x = %6\n"
                                    "  end-scope %6\n"
                                    "  end-scope %5\n"
                                    "  end-scope %3\n"
                                    "  end-scope %2\n"
                                    "  end-scope $1\n"
                                    "  init $ret = .ok\n"
                                    "  jump c2\n"
                                    "b2:\n"
                                    "  case %1 .b -> b7, b6\n"
                                    "b3:\n"
                                    "  %2: Result<Buffer<u8>, E> = call main.f()\n"
                                    "  case %2 .ok -> b4, b5\n"
                                    "b4:\n"
                                    "  %3: Buffer<u8> = move %2.ok\n"
                                    "  init $1 = %3\n"
                                    "  jump b1\n"
                                    "b5:\n"
                                    "  %4: E = copy %2.err\n"
                                    "  init $ret = .err(%4)\n"
                                    "  jump c6\n"
                                    "b6:\n"
                                    "  unreachable\n"
                                    "b7:\n"
                                    "  %5: Buffer<u8> = call main.make()\n"
                                    "  init $1 = %5\n"
                                    "  jump b1\n"
                                    "c1:\n"
                                    "  return\n"
                                    "c2:\n"
                                    "  end-scope x\n"
                                    "  jump c1\n"
                                    "c3:\n"
                                    "  end-scope $1\n"
                                    "  jump c2\n"
                                    "c4:\n"
                                    "  end-scope %2\n"
                                    "  jump c3\n"
                                    "c5:\n"
                                    "  end-scope %3\n"
                                    "  jump c4\n"
                                    "c6:\n"
                                    "  end-scope %5\n"
                                    "  jump c5\n");
}

// The temporary of one arm is begun before the first test and ends after the join, on both ways.
TEST(FlowHandling, ATemporaryInOneArmOfAMatchStatementVerifies) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "enum K { a, b }\n"
                                      "fn make() -> Buffer<u8> => make()\n"
                                      "fn consume(take b: Buffer<u8>) {}\n"
                                      "fn save() throws(E) {}\n"
                                      "fn f(k: K) {\n"
                                      "    match k {\n"
                                      "        .a => consume(make()),\n"
                                      "        .b => {},\n"
                                      "    }\n"
                                      "}\n"
                                      "fn g() {\n"
                                      "    save() catch consume(make())\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param k: K\n"
                                  "b0:\n"
                                  "  %1: K = copy k\n"
                                  "  begin %2\n"
                                  "  case %1 .a -> b3, b2\n"
                                  "b1:\n"
                                  "  end-scope %2\n"
                                  "  jump c1\n"
                                  "b2:\n"
                                  "  case %1 .b -> b5, b4\n"
                                  "b3:\n"
                                  "  %2: Buffer<u8> = call main.make()\n"
                                  "  call main.consume(take %2)\n"
                                  "  jump b1\n"
                                  "b4:\n"
                                  "  unreachable\n"
                                  "b5:\n"
                                  "  jump b1\n"
                                  "c1:\n"
                                  "  return\n");
    EXPECT_EQ(printed(made, "g"), "fn main.g\n"
                                  "b0:\n"
                                  "  %1: Result<void, E> = call main.save()\n"
                                  "  begin %2\n"
                                  "  case %1 .ok -> b1, b2\n"
                                  "b1:\n"
                                  "  jump b3\n"
                                  "b2:\n"
                                  "  %2: Buffer<u8> = call main.make()\n"
                                  "  call main.consume(take %2)\n"
                                  "  jump b3\n"
                                  "b3:\n"
                                  "  end-scope %2\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

TEST(FlowHandling, ThrowAndReturnAreNormalized) {
    const Lowered made = lowered_main("enum E { bad, worse(u8) }\n"
                                      "fn f(n: u8) -> u8 throws(E) {\n"
                                      "    if n == 0 {\n"
                                      "        throw .worse(n)\n"
                                      "    }\n"
                                      "    return n\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param n: u8\n"
                                  "  local $ret: Result<u8, E>\n"
                                  "b0:\n"
                                  "  %1: u8 = copy n\n"
                                  "  %2: u8 = const 0\n"
                                  "  %3: bool = eq %1, %2\n"
                                  "  branch %3 -> b1 [%1 == %2], b2 [%1 != %2]\n"
                                  "b1:\n"
                                  "  %4: u8 = copy n\n"
                                  "  begin %5\n"
                                  "  %5: E = aggregate main.E.worse(%4)\n"
                                  "  init $ret = .err(%5)\n"
                                  "  jump c2\n"
                                  "b2:\n"
                                  "  %6: u8 = copy n\n"
                                  "  init $ret = .ok(%6)\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope %5\n"
                                  "  jump c1\n");
}

TEST(FlowHandling, AWrittenResultIsStoredAsItIs) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "fn g(n: u8) -> Result<u8, E> => .ok(n)\n"
                                      "fn f(n: u8) -> Result<u8, E> {\n"
                                      "    let v = g(n)?\n"
                                      "    return .ok(v)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param n: u8\n"
                                  "  local $ret: Result<u8, E>\n"
                                  "  local v: u8\n"
                                  "b0:\n"
                                  "  begin v\n"
                                  "  %1: u8 = copy n\n"
                                  "  %2: Result<u8, E> = call main.g(%1)\n"
                                  "  case %2 .ok -> b1, b2\n"
                                  "b1:\n"
                                  "  %3: u8 = copy %2.ok\n"
                                  "  init v = %3\n"
                                  "  %5: u8 = copy v\n"
                                  "  %6: Result<u8, E> = aggregate .ok(%5)\n"
                                  "  init $ret = %6\n"
                                  "  jump c2\n"
                                  "b2:\n"
                                  "  %4: E = copy %2.err\n"
                                  "  init $ret = .err(%4)\n"
                                  "  jump c2\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope v\n"
                                  "  jump c1\n");
}

// A test has no $ret: the error edge records the failure and leaves through the chain.
TEST(FlowHandling, TestsRecordFailures) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "fn check(n: u8) -> u8 throws(E) => n\n"
                                      "test \"t\" {\n"
                                      "    let v = check(1)?\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "\"t\""), "test \"t\"\n"
                                      "  local v: u8\n"
                                      "b0:\n"
                                      "  begin v\n"
                                      "  %1: u8 = const 1\n"
                                      "  %2: Result<u8, E> = call main.check(%1)\n"
                                      "  case %2 .ok -> b1, b2\n"
                                      "b1:\n"
                                      "  %3: u8 = copy %2.ok\n"
                                      "  init v = %3\n"
                                      "  jump c2\n"
                                      "b2:\n"
                                      "  %4: E = copy %2.err\n"
                                      "  fail-test %4\n"
                                      "  jump c2\n"
                                      "c1:\n"
                                      "  return\n"
                                      "c2:\n"
                                      "  end-scope v\n"
                                      "  jump c1\n");
}

TEST(FlowHandling, AQuestionMarkInALoopLeavesThroughItsItems) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "fn check(i: usize) -> usize throws(E) => i\n"
                                      "fn run(take buf: Buffer<u8>, n: usize) throws(E) {\n"
                                      "    for i in 0..n {\n"
                                      "        let b = check(i)?\n"
                                      "    }\n"
                                      "}\n");
    // The one write of the counter $1 is its first: the failure leaves before the step.
    EXPECT_EQ(trace(made, "run", {true, false}),
              (Events{"write $1", "consume %1", "write i", "consume %5", "call main.check",
                      "write $ret", "consume %9", "end b", "end i", "end buf"}));
}

// The loan of the base, the index and its check come before the call that fails, and no write
// after.
TEST(FlowHandling, AFailingQuestionMarkSkipsTheRest) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "fn byte() -> u8 throws(E) => 1\n"
                                      "fn f(edit p: Buffer<u8>) throws(E) {\n"
                                      "    p[0] = byte()?\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param edit p: Buffer<u8>\n"
                                  "  local $ret: Result<void, E>\n"
                                  "b0:\n"
                                  "  %1: Buffer<u8> = borrow edit p\n"
                                  "  %2: usize = const 0\n"
                                  "  %3: usize = len %1\n"
                                  "  check-index %2, %3\n"
                                  "  %4: Result<u8, E> = call main.byte()\n"
                                  "  case %4 .ok -> b1, b2\n"
                                  "b1:\n"
                                  "  %5: u8 = copy %4.ok\n"
                                  "  store %1[%2] = %5\n"
                                  "  init $ret = .ok\n"
                                  "  jump c1\n"
                                  "b2:\n"
                                  "  %6: E = copy %4.err\n"
                                  "  init $ret = .err(%6)\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
    EXPECT_EQ(trace(made, "f", {false}), (Events{"call main.byte", "write $ret", "consume %6"}));
}

TEST(FlowHandling, TracesOfAFailingQuestionMark) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "fn open() -> Buffer<u8> throws(E) => open()?\n"
                                      "fn size(b: Buffer<u8>) -> usize throws(E) => b.len\n"
                                      "fn run() throws(E) {\n"
                                      "    let buf = open()?\n"
                                      "    let n = size(buf)?\n"
                                      "}\n");
    EXPECT_EQ(trace(made, "run", {false}),
              (Events{"call main.open", "write $ret", "consume %3", "end %1", "end buf"}));
    EXPECT_EQ(trace(made, "run", {true, false}),
              (Events{"call main.open", "write buf", "consume %2", "end %2", "end %1",
                      "call main.size", "write $ret", "consume %7", "end n", "end buf"}));
    EXPECT_EQ(
        trace(made, "run", {true, true}),
        (Events{"call main.open", "write buf", "consume %2", "end %2", "end %1", "call main.size",
                "write n", "consume %6", "write $ret", "end n", "end buf"}));
}

// An owned temporary is moved into a local of the statement, so an arm that binds the whole value
// does not consume what another arm reads. A parenthesized binding is such a temporary.
TEST(FlowHandling, AnOwnedTemporaryScrutineeIsMovedIntoAHiddenLocal) {
    const Lowered made = lowered_main("enum Shape { flat(u8), deep(Buffer<u8>) }\n"
                                      "fn make() -> Shape => make()\n"
                                      "fn keep(take s: Shape) {}\n"
                                      "fn show(n: u8) {}\n"
                                      "fn f() {\n"
                                      "    match make() {\n"
                                      "        .flat(n) => show(n),\n"
                                      "        s => keep(s),\n"
                                      "    }\n"
                                      "}\n"
                                      "fn g(take s: Shape) {\n"
                                      "    match (s) {\n"
                                      "        .flat(n) => show(n),\n"
                                      "        other => keep(other),\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  local $1: Shape\n"
                                  "  local n: u8\n"
                                  "  local s: Shape\n"
                                  "b0:\n"
                                  "  begin %1\n"
                                  "  %1: Shape = call main.make()\n"
                                  "  begin $1\n"
                                  "  init $1 = %1\n"
                                  "  begin %4\n"
                                  "  begin %5\n"
                                  "  case $1 .flat -> b3, b2\n"
                                  "b1:\n"
                                  "  end-scope %5\n"
                                  "  end-scope %4\n"
                                  "  end-scope $1\n"
                                  "  end-scope %1\n"
                                  "  jump c1\n"
                                  "b2:\n"
                                  "  begin s\n"
                                  "  %4: Shape = move $1\n"
                                  "  init s = %4\n"
                                  "  %5: Shape = move s\n"
                                  "  call main.keep(take %5)\n"
                                  "  end-scope s\n"
                                  "  jump b1\n"
                                  "b3:\n"
                                  "  begin n\n"
                                  "  %2: u8 = copy $1.flat.0\n"
                                  "  init n = %2\n"
                                  "  %3: u8 = copy n\n"
                                  "  call main.show(%3)\n"
                                  "  end-scope n\n"
                                  "  jump b1\n"
                                  "c1:\n"
                                  "  return\n");
    const std::string parenthesized = printed(made, "g");
    auto blocks = block_lines(parenthesized);
    EXPECT_EQ(blocks["b0"], (std::vector<std::string>{"begin s", "begin %1", "%1: Shape = move s",
                                                      "begin $1", "init $1 = %1", "begin %4",
                                                      "begin %5", "case $1 .flat -> b3, b2"}));
}

// The value of a match is in a local of the statement already, so it is tested and bound there.
TEST(FlowHandling, AJoinedValueIsTestedWhereItIs) {
    const Lowered made = lowered_main("enum K { a, b }\n"
                                      "enum W { full(Buffer<u8>), bare }\n"
                                      "fn make() -> W => make()\n"
                                      "fn keep(take w: W) {}\n"
                                      "fn f(k: K) {\n"
                                      "    match match k { .a => make(), .b => make() } {\n"
                                      "        v => keep(v),\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param k: K\n"
                                  "  local $1: W\n"
                                  "  local v: W\n"
                                  "b0:\n"
                                  "  %1: K = copy k\n"
                                  "  begin $1\n"
                                  "  begin %2\n"
                                  "  begin %3\n"
                                  "  case %1 .a -> b3, b2\n"
                                  "b1:\n"
                                  "  begin %4\n"
                                  "  begin %5\n"
                                  "  jump b7\n"
                                  "b2:\n"
                                  "  case %1 .b -> b5, b4\n"
                                  "b3:\n"
                                  "  %2: W = call main.make()\n"
                                  "  init $1 = %2\n"
                                  "  jump b1\n"
                                  "b4:\n"
                                  "  unreachable\n"
                                  "b5:\n"
                                  "  %3: W = call main.make()\n"
                                  "  init $1 = %3\n"
                                  "  jump b1\n"
                                  "b6:\n"
                                  "  end-scope %5\n"
                                  "  end-scope %4\n"
                                  "  end-scope %3\n"
                                  "  end-scope %2\n"
                                  "  end-scope $1\n"
                                  "  jump c1\n"
                                  "b7:\n"
                                  "  begin v\n"
                                  "  %4: W = move $1\n"
                                  "  init v = %4\n"
                                  "  %5: W = move v\n"
                                  "  call main.keep(take %5)\n"
                                  "  end-scope v\n"
                                  "  jump b6\n"
                                  "c1:\n"
                                  "  return\n");
}

// The operand of ? and catch, and a fallback, are transferred where they are bare bindings.
TEST(FlowHandling, ABareBindingOperandIsTransferredFirst) {
    const Lowered made =
        lowered_main("enum E { bad }\n"
                     "fn f(take r: Result<Buffer<u8>, E>) throws(E) {\n"
                     "    let b = r?\n"
                     "}\n"
                     "fn g(take r: Result<Buffer<u8>, E>, take spare: Buffer<u8>) {\n"
                     "    let b = r catch spare\n"
                     "}\n");
    const std::string propagated = printed(made, "f");
    auto blocks = block_lines(propagated);
    EXPECT_EQ(blocks["b0"], (std::vector<std::string>{"begin r", "begin b", "begin %1",
                                                      "%1: Result<Buffer<u8>, E> = move r",
                                                      "case %1 .ok -> b1, b2"}));
    EXPECT_EQ(printed(made, "g"), "fn main.g\n"
                                  "  param take r: Result<Buffer<u8>, E>\n"
                                  "  param take spare: Buffer<u8>\n"
                                  "  local b: Buffer<u8>\n"
                                  "  local $1: Buffer<u8>\n"
                                  "b0:\n"
                                  "  begin r\n"
                                  "  begin spare\n"
                                  "  begin b\n"
                                  "  begin %1\n"
                                  "  %1: Result<Buffer<u8>, E> = move r\n"
                                  "  begin $1\n"
                                  "  begin %2\n"
                                  "  begin %3\n"
                                  "  case %1 .ok -> b1, b2\n"
                                  "b1:\n"
                                  "  %2: Buffer<u8> = move %1.ok\n"
                                  "  init $1 = %2\n"
                                  "  jump b3\n"
                                  "b2:\n"
                                  "  %3: Buffer<u8> = move spare\n"
                                  "  init $1 = %3\n"
                                  "  jump b3\n"
                                  "b3:\n"
                                  "  begin %4\n"
                                  "  %4: Buffer<u8> = move $1\n"
                                  "  init b = %4\n"
                                  "  end-scope %4\n"
                                  "  end-scope %3\n"
                                  "  end-scope %2\n"
                                  "  end-scope $1\n"
                                  "  end-scope %1\n"
                                  "  jump c4\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope r\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope spare\n"
                                  "  jump c2\n"
                                  "c4:\n"
                                  "  end-scope b\n"
                                  "  jump c3\n");
}

// A case test is by name, so a case of a type parameter is tested all the same, and what it binds
// is left open. After an arm that takes everything, an arm has no way in.
TEST(FlowHandling, AMatchOnAnOpenTypeTestsCasesByName) {
    const Lowered made = lowered_main("fn f<T>(take x: T) {\n"
                                      "    match x {\n"
                                      "        .a(v) => {},\n"
                                      "        other => {},\n"
                                      "    }\n"
                                      "    match x {\n"
                                      "        _ => {},\n"
                                      "        .a => {},\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param take x: T\n"
                                  "  local v: ?\n"
                                  "  local other: T\n"
                                  "b0:\n"
                                  "  begin x\n"
                                  "  %1: T = borrow read x\n"
                                  "  begin %2\n"
                                  "  begin %3\n"
                                  "  case %1 .a -> b3, b2\n"
                                  "b1:\n"
                                  "  end-scope %3\n"
                                  "  end-scope %2\n"
                                  "  %4: T = borrow read x\n"
                                  "  jump b5\n"
                                  "b2:\n"
                                  "  begin other\n"
                                  "  %3: T = transfer? %1\n"
                                  "  init other = %3\n"
                                  "  end-scope other\n"
                                  "  jump b1\n"
                                  "b3:\n"
                                  "  begin v\n"
                                  "  %2: ? = transfer? %1.a.0\n"
                                  "  init v = %2\n"
                                  "  end-scope v\n"
                                  "  jump b1\n"
                                  "b4:\n"
                                  "  jump c2\n"
                                  "b5:\n"
                                  "  jump b4\n"
                                  "b6: (unreached)\n"
                                  "  jump b4\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope x\n"
                                  "  jump c1\n");
}

// A match with no arm, or whose arms all leave, gives no way on. What follows is lowered all the
// same, into blocks that nothing reaches.
TEST(FlowHandling, OperandsThatNoPathLeavesAreStillLowered) {
    const Lowered made = lowered_main("enum Never { }\n"
                                      "enum E { bad }\n"
                                      "enum K { a, b }\n"
                                      "struct H { v: u8 }\n"
                                      "fn one() {}\n"
                                      "fn two(a: u8, b: Buffer<u8>) {}\n"
                                      "fn id<T>(take x: T) -> T => x\n"
                                      "fn make() -> Buffer<u8> => make()\n"
                                      "fn check() -> bool throws(E) => true\n"
                                      "fn cond(e: Never) {\n"
                                      "    if match e {} {\n"
                                      "        one()\n"
                                      "    }\n"
                                      "}\n"
                                      "fn upper(e: Never, n: usize) {\n"
                                      "    for i in n..match e {} {\n"
                                      "        one()\n"
                                      "    }\n"
                                      "}\n"
                                      "fn argument(e: Never) {\n"
                                      "    two(match e {}, make())\n"
                                      "}\n"
                                      "fn part(e: Never) {\n"
                                      "    let h = H { v: match e {} }\n"
                                      "}\n"
                                      "fn element(e: Never, edit p: Buffer<u8>) {\n"
                                      "    p[match e {}] = 1\n"
                                      "    p[0] += match e {}\n"
                                      "}\n"
                                      "fn returned(e: Never) -> u8 {\n"
                                      "    return match e {}\n"
                                      "}\n"
                                      "fn leaves(k: K) {\n"
                                      "    let x = match k {\n"
                                      "        .a => { return },\n"
                                      "        .b => { return },\n"
                                      "    }\n"
                                      "    one()\n"
                                      "}\n"
                                      "fn passed(k: K) {\n"
                                      "    _ = id(match k {\n"
                                      "        .a => { return },\n"
                                      "        .b => { return },\n"
                                      "    })\n"
                                      "}\n"
                                      "fn caught() throws(E) {\n"
                                      "    if check() catch { throw .bad } {\n"
                                      "        one()\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "cond"), "fn main.cond\n"
                                     "  param e: Never\n"
                                     "  local $1: bool\n"
                                     "b0:\n"
                                     "  %1: Never = copy e\n"
                                     "  begin $1\n"
                                     "  unreachable\n"
                                     "b1: (unreached)\n"
                                     "  call main.one()\n"
                                     "  jump b2\n"
                                     "b2: (unreached)\n"
                                     "  end-scope $1\n"
                                     "  jump c1\n"
                                     "b3: (unreached)\n"
                                     "  %2: bool = copy $1\n"
                                     "  branch %2 -> b1, b2\n"
                                     "c1: (unreached)\n"
                                     "  return\n");
    // The counter still has its first value and its test.
    EXPECT_NE(printed(made, "upper").find("  init $2 = %1\n"), std::string::npos);
    EXPECT_NE(printed(made, "argument").find("call main.two(%2, %4)"), std::string::npos);
    EXPECT_NE(printed(made, "part").find("aggregate main.H { v: %"), std::string::npos);
    EXPECT_NE(printed(made, "element").find("  store %"), std::string::npos);
    EXPECT_NE(printed(made, "returned").find("  init $ret = %"), std::string::npos);
    EXPECT_NE(printed(made, "leaves").find(": (unreached)\n  call main.one()\n"),
              std::string::npos);
    EXPECT_NE(printed(made, "passed").find("call main.id()"), std::string::npos);
    EXPECT_NE(printed(made, "caught").find("init $ret = .err(%"), std::string::npos);
}

// The first and third examples of the control-flow form's description.
constexpr std::string_view kFiles{"import std.fs.{File, IoError}\n"
                                  "fn save(take file: File, n: usize) throws(IoError) {\n"
                                  "    if n == 0 { return }\n"
                                  "    file.close()?\n"
                                  "}\n"
                                  "fn run(path: str) throws(IoError) {\n"
                                  "    let file = File.open(path)?\n"
                                  "    file.close()?\n"
                                  "}\n"};

// close takes its receiver, so the file is moved into a temporary that the call consumes. open
// reads its path, and a str holds a view, so it is borrowed.
TEST(FlowHandling, TheSpecExamples) {
    const Lowered made = lowered_main(std::string{kFiles});
    EXPECT_EQ(printed(made, "save"), "fn main.save\n"
                                     "  param take file: File\n"
                                     "  param n: usize\n"
                                     "  local $ret: Result<void, IoError>\n"
                                     "b0:\n"
                                     "  begin file\n"
                                     "  %1: usize = copy n\n"
                                     "  %2: usize = const 0\n"
                                     "  %3: bool = eq %1, %2\n"
                                     "  branch %3 -> b1 [%1 == %2], b2 [%1 != %2]\n"
                                     "b1:\n"
                                     "  init $ret = .ok\n"
                                     "  jump c2\n"
                                     "b2:\n"
                                     "  begin %4\n"
                                     "  %4: File = move file\n"
                                     "  %5: Result<void, IoError> = call File.close(take %4)\n"
                                     "  case %5 .ok -> b3, b4\n"
                                     "b3:\n"
                                     "  end-scope %4\n"
                                     "  init $ret = .ok\n"
                                     "  jump c2\n"
                                     "b4:\n"
                                     "  %6: IoError = copy %5.err\n"
                                     "  init $ret = .err(%6)\n"
                                     "  jump c3\n"
                                     "c1:\n"
                                     "  return\n"
                                     "c2:\n"
                                     "  end-scope file\n"
                                     "  jump c1\n"
                                     "c3:\n"
                                     "  end-scope %4\n"
                                     "  jump c2\n");
    EXPECT_EQ(printed(made, "run"), "fn main.run\n"
                                    "  param path: str\n"
                                    "  local $ret: Result<void, IoError>\n"
                                    "  local file: File\n"
                                    "b0:\n"
                                    "  begin file\n"
                                    "  %1: str = borrow read path\n"
                                    "  begin %2\n"
                                    "  %2: Result<File, IoError> = call File.open(%1)\n"
                                    "  case %2 .ok -> b1, b2\n"
                                    "b1:\n"
                                    "  begin %3\n"
                                    "  %3: File = move %2.ok\n"
                                    "  init file = %3\n"
                                    "  end-scope %3\n"
                                    "  end-scope %2\n"
                                    "  begin %5\n"
                                    "  %5: File = move file\n"
                                    "  %6: Result<void, IoError> = call File.close(take %5)\n"
                                    "  case %6 .ok -> b3, b4\n"
                                    "b2:\n"
                                    "  %4: IoError = copy %2.err\n"
                                    "  init $ret = .err(%4)\n"
                                    "  jump c3\n"
                                    "b3:\n"
                                    "  end-scope %5\n"
                                    "  init $ret = .ok\n"
                                    "  jump c2\n"
                                    "b4:\n"
                                    "  %7: IoError = copy %6.err\n"
                                    "  init $ret = .err(%7)\n"
                                    "  jump c4\n"
                                    "c1:\n"
                                    "  return\n"
                                    "c2:\n"
                                    "  end-scope file\n"
                                    "  jump c1\n"
                                    "c3:\n"
                                    "  end-scope %2\n"
                                    "  jump c2\n"
                                    "c4:\n"
                                    "  end-scope %5\n"
                                    "  jump c2\n");
}

// The file leaves the Result of open for the binding, and the binding for close, which consumes it
// whether or not it fails.
TEST(FlowHandling, OwnershipLeavesAResultPayloadForCloseOnce) {
    const Lowered made = lowered_main(std::string{kFiles});
    EXPECT_EQ(trace(made, "run", {true, true}),
              (Events{"call File.open", "write file", "consume %3", "end %3", "end %2",
                      "call File.close", "consume %5", "end %5", "write $ret", "end file"}));
    const Events failed = trace(made, "run", {true, false});
    EXPECT_EQ(failed, (Events{"call File.open", "write file", "consume %3", "end %3", "end %2",
                              "call File.close", "consume %5", "write $ret", "consume %7", "end %5",
                              "end file"}));
    EXPECT_EQ(std::ranges::count(failed, "consume %5"), 1);
}

}  // namespace

namespace {

// A path through a type parameter names what the type that it stands for supplies, so the tables
// hold no target for it, and the graph holds an open member. Every place where a value is taken
// meets one here.
TEST(FlowHandling, APathThroughATypeParameterLowersWhereverAValueStands) {
    const std::string_view head = "enum E { bad }\n"
                                  "enum Opt<V> { nothing, some(V) }\n"
                                  "struct S { v: u8 }\n"
                                  "fn use1(x: u8) {}\n"
                                  "fn use2(edit x: u8) {}\n";
    const auto bodies = std::to_array<std::string_view>({
        "fn f<T>() { _ = T.zero == T.zero }",
        "fn f<T>() { if T.flag {} }",
        "fn f<T>() { var x = u8(1)\n x += T.one }",
        "fn f<T>() { _ = (T.x).y }",
        "fn f<T>(p: View<u8>) { _ = p[T.i] }",
        "fn f<T>(p: View<u8>) { _ = p[T.a..T.b] }",
        "fn f<T>(edit p: ViewMut<u8>) { p[T.i] = T.v }",
        "fn f<T>() { for i in 0..T.n {} }",
        "fn f<T>() { for i in T.lo..T.hi {} }",
        "fn f<T>() { _ = -T.x }",
        "fn f<T>() { _ = !T.a && T.b }",
        "fn f<T>() { _ = u8(T.x) }",
        "fn f<T>() { match T.zero { _ => {} } }",
        "fn f<T>() { _ = T.x catch T.y }",
        "fn f<T>() { (T.x).go() }",
        "fn f<T>() { _ = T.x.len }",
        "fn f<T>() { _ = (T.x).len }",
        "fn f<T>() throws(E) { let a = T.x? }",
        "fn f<T>() { let a = T.x\n _ = a }",
        "fn f<T>() { var a = u8(1)\n a = T.x }",
        "fn f<T>() { use1(T.x) }",
        "fn f<T>(k: Opt<u8>) { let a = match k { .nothing => T.x, other => T.y }\n _ = a }",
        "fn f<T>() -> u8 { return T.x }",
        "fn f<T>() throws(E) { throw T.x }",
        "fn f<T>() { let s = S { v: T.x }\n _ = s }",
        "fn f<T>() { _ = [T.x, T.y] }",
        "fn f<T>() { assert(T.x) }",
        "fn f<T>() { _ = Opt.nothing.x == 1 }",
        "fn f<T>() { T.x = 1 }",
        "fn f<T>() { T.x += 1 }",
        "fn f<T>() { (T.x).y = 1 }",
        "fn f<T>() { use2(T.x) }",
        "fn f<T>() { T.x[0] = T.x[1] }",
        "fn f<T>() { _ = T.x catch |e| {} }",
        // ? on what is open, in a function that has nowhere to put the error.
        "fn f<T>() { let a = T.x? }",
        "fn f<T>(take x: T) { let a = x? }",
        "struct G<V> {\n v: V\n fn f() { let a = v.y? }\n }",
    });
    for (const std::string_view body : bodies) {
        SCOPED_TRACE(body);
        EXPECT_NO_THROW(
            { const Lowered made = lowered_main(std::string{head} + std::string{body} + "\n"); });
    }
}

TEST(FlowHandling, AnOpenValueIsNamedAsItIsWritten) {
    const Lowered made = lowered_main("fn f<T>() {\n"
                                      "    let a = T.x\n"
                                      "    let b = (T.y).z\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  local a: ?\n"
                                  "  local b: ?\n"
                                  "b0:\n"
                                  "  begin a\n"
                                  "  begin %1\n"
                                  "  %1: ? = value? T.x\n"
                                  "  init a = %1\n"
                                  "  end-scope %1\n"
                                  "  begin b\n"
                                  "  begin %2\n"
                                  "  %2: ? = value? T.y\n"
                                  "  begin %3\n"
                                  "  %3: ? = transfer? %2.z?\n"
                                  "  init b = %3\n"
                                  "  end-scope %3\n"
                                  "  end-scope %2\n"
                                  "  jump c3\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope a\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope b\n"
                                  "  jump c2\n");
}

// The checker asks nothing of an operand that stands beside an open one, so a call of void can
// stand where an instruction takes a value. It has none, and the graph holds an open value for it.
TEST(FlowHandling, AVoidOperandBesideAnOpenOneIsAnOpenValue) {
    const Lowered made = lowered_main("fn use1(x: u8) {}\n"
                                      "fn f<T>() {\n"
                                      "    T.x += use1(1)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "b0:\n"
                                  "  begin %1\n"
                                  "  %1: ? = value? T.x\n"
                                  "  %2: ? = borrow read %1\n"
                                  "  %3: u8 = const 1\n"
                                  "  call main.use1(%3)\n"
                                  "  begin %4\n"
                                  "  %4: ? = value? use1(1)\n"
                                  "  begin %5\n"
                                  "  %5: ? = add %2, %4\n"
                                  "  store %1 = %5\n"
                                  "  end-scope %5\n"
                                  "  end-scope %4\n"
                                  "  end-scope %1\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

TEST(FlowHandling, AVoidOperandBesideAnOpenOneLowers) {
    const auto bodies = std::to_array<std::string_view>({
        "fn f<T>(x: T) { _ = x < use1(1) }",
        "fn f<T>(x: T) { if x == use1(1) {} }",
        "fn f<T>() { _ = T.x + use1(1) }",
        "fn f<T>() { _ = use1(1) == T.x }",
        "fn f<T>(x: T) { var y = x\n y += use1(1) }",
        "fn f<T>() { T.x += use1(1) }",
        "fn f<T>(x: T) { _ = x[use1(1)] }",
        "fn f<T>() { _ = T.x[0..use1(1)] }",
        "fn f<T>(x: T) { for i in x..use1(1) {} }",
        "fn f<T>(x: T) { for i in use1(1)..x {} }",
        "fn f<T>(x: T) { x[use1(1)] = 1 }",
        "fn f<T>(x: T) { _ = x[..^use1(1)] }",
        "fn f<T>(x: T) -> u8 => x + use1(1)",
        "struct W<V> { a: V, b: V = V.zero + use1(1) }",
        "test \"t\" { _ = Opt.nothing.x + use1(1) }",
    });
    for (const std::string_view body : bodies) {
        SCOPED_TRACE(body);
        EXPECT_NO_THROW({
            const Lowered made = lowered_main("enum Opt<V> { nothing, some(V) }\n"
                                              "fn use1(x: u8) {}\n" +
                                              std::string{body} + "\n");
        });
    }
}

// The checker asks nothing of ? on an open type, so it stands in a function that returns no Result.
// There its error edge leaves without a write.
TEST(FlowHandling, AQuestionMarkWithoutAResultLeaves) {
    const Lowered made = lowered_main("fn f<T>(take x: T) {\n"
                                      "    let a = x?\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param take x: T\n"
                                  "  local a: ?\n"
                                  "b0:\n"
                                  "  begin x\n"
                                  "  begin a\n"
                                  "  begin %1\n"
                                  "  %1: T = transfer? x\n"
                                  "  case %1 .ok -> b1, b2\n"
                                  "b1:\n"
                                  "  begin %2\n"
                                  "  %2: ? = transfer? %1.ok\n"
                                  "  init a = %2\n"
                                  "  end-scope %2\n"
                                  "  end-scope %1\n"
                                  "  jump c3\n"
                                  "b2:\n"
                                  "  begin %3\n"
                                  "  %3: ? = transfer? %1.err\n"
                                  "  jump c5\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope x\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope a\n"
                                  "  jump c2\n"
                                  "c4:\n"
                                  "  end-scope %1\n"
                                  "  jump c3\n"
                                  "c5:\n"
                                  "  end-scope %3\n"
                                  "  jump c4\n");
}

// An argument, the value of an arm and the fallback of a catch are not left out.
TEST(FlowHandling, AnOpenValueIsNotDropped) {
    const Lowered made = lowered_main("enum K { a, b }\n"
                                      "fn g(x: u8) {}\n"
                                      "fn argument<T>() { g(T.x) }\n"
                                      "fn arm<T>(k: K) {\n"
                                      "    let v = match k { .a => T.x, .b => T.y }\n"
                                      "}\n"
                                      "fn fallback<T>() { let v = T.x catch T.y }\n");
    const std::string argument = printed(made, "argument");
    EXPECT_NE(argument.find("%1: ? = value? T.x\n"), std::string::npos);
    EXPECT_NE(argument.find("call main.g(%2)\n"), std::string::npos);
    const std::string arm = printed(made, "arm");
    EXPECT_NE(arm.find("value? T.x\n  init $1 = %"), std::string::npos);
    EXPECT_NE(arm.find("value? T.y\n  init $1 = %"), std::string::npos);
    const std::string fallback = printed(made, "fallback");
    EXPECT_NE(fallback.find("value? T.y\n  init $1 = %"), std::string::npos);
}

}  // namespace
