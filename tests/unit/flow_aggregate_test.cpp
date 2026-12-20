// The lowering of struct, array and case literals, field defaults and views of static data: each
// golden is written from its source by hand, and every lowered graph verifies
// (flow_fixture::lowered).
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "flow_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using flow_fixture::Lowered;
using flow_fixture::printed;
using flow_fixture::trace;

// The graphs of one module "main".
[[nodiscard]] Lowered lowered_main(std::string text) {
    return flow_fixture::lowered({{.path = "main", .text = std::move(text)}});
}

constexpr std::string_view kHolder{"struct Holder { n: u8, bytes: [u8; 2] = [1, 2], m: u8 = 3 }\n"};

TEST(FlowAggregate, OmittedDefaultsComeAfterWrittenFields) {
    const Lowered made = lowered_main(std::string{kHolder} + "fn f() {\n"
                                                             "    let h = Holder { m: 4, n: 1 }\n"
                                                             "}\n");
    EXPECT_EQ(printed(made, "f", {.spans = false, .work = true}),
              "fn main.f\n"
              "  local h: Holder\n"
              "b0:\n"
              "  begin h\n"
              "  %1: u8 = const 4\n"
              "  %2: u8 = const 1\n"
              "  begin %3\n"
              "  %3: [u8; 2] = default main.Holder.bytes\n"
              "  begin %4\n"
              "  %4: Holder = aggregate main.Holder { m: %1, n: %2, bytes: %3 }\n"
              "  init h = %4\n"
              "  end-scope %4\n"
              "  end-scope %3\n"
              "  jump c2\n"
              "c1:\n"
              "  return\n"
              "c2:\n"
              "  end-scope h\n"
              "  jump c1\n"
              "work: nodes 5, blocks 3, instructions 11, temporaries 4\n"
              "uses: default main.Holder.bytes\n");
}

// The default is one statement that nothing leaves early, so its temporaries end before the body.
TEST(FlowAggregate, TheDefaultHasItsOwnGraph) {
    const Lowered made = lowered_main(std::string{kHolder});
    EXPECT_EQ(printed(made, "Holder.bytes", {.spans = false, .work = true}),
              "default main.Holder.bytes\n"
              "  local $ret: [u8; 2]\n"
              "b0:\n"
              "  %1: u8 = const 1\n"
              "  %2: u8 = const 2\n"
              "  begin %3\n"
              "  %3: [u8; 2] = aggregate [%1, %2]\n"
              "  init $ret = %3\n"
              "  end-scope %3\n"
              "  jump c1\n"
              "c1:\n"
              "  return\n"
              "work: nodes 3, blocks 2, instructions 6, temporaries 3\n"
              "uses: none\n");
}

TEST(FlowAggregate, OwnershipMovesFromADefaultIntoItsStruct) {
    const Lowered made = lowered_main(std::string{kHolder} + "fn f() {\n"
                                                             "    let h = Holder { n: 1 }\n"
                                                             "}\n");
    EXPECT_EQ(printed(made, "f"),
              "fn main.f\n"
              "  local h: Holder\n"
              "b0:\n"
              "  begin h\n"
              "  %1: u8 = const 1\n"
              "  begin %2\n"
              "  %2: [u8; 2] = default main.Holder.bytes\n"
              "  %3: u8 = default main.Holder.m\n"
              "  begin %4\n"
              "  %4: Holder = aggregate main.Holder { n: %1, bytes: %2, m: %3 }\n"
              "  init h = %4\n"
              "  end-scope %4\n"
              "  end-scope %2\n"
              "  jump c2\n"
              "c1:\n"
              "  return\n"
              "c2:\n"
              "  end-scope h\n"
              "  jump c1\n");
    EXPECT_EQ(trace(made, "f", {}),
              (std::vector<std::string>{"consume %1", "consume %2", "consume %3", "write h",
                                        "consume %4", "end %4", "end %2", "end h"}));
}

TEST(FlowAggregate, ADefaultThatBuildsItsOwnStructDoesNotLoop) {
    const Lowered made = lowered_main("struct Node { next: Option<u8> = .none }\n"
                                      "struct A { n: u8 = count(B {}) }\n"
                                      "struct B { m: u8 = size(A {}) }\n"
                                      "fn count(b: B) -> u8 => 1\n"
                                      "fn size(a: A) -> u8 => 2\n");
    EXPECT_EQ(printed(made, "Node.next"), "default main.Node.next\n"
                                          "  local $ret: Option<u8>\n"
                                          "b0:\n"
                                          "  %1: Option<u8> = aggregate .none\n"
                                          "  init $ret = %1\n"
                                          "  jump c1\n"
                                          "c1:\n"
                                          "  return\n");
    EXPECT_EQ(printed(made, "A.n", {.spans = false, .work = true}),
              "default main.A.n\n"
              "  local $ret: u8\n"
              "b0:\n"
              "  %1: u8 = default main.B.m\n"
              "  begin %2\n"
              "  %2: B = aggregate main.B { m: %1 }\n"
              "  %3: B = borrow read %2\n"
              "  %4: u8 = call main.count(%3)\n"
              "  init $ret = %4\n"
              "  end-scope %2\n"
              "  jump c1\n"
              "c1:\n"
              "  return\n"
              "work: nodes 2, blocks 2, instructions 7, temporaries 4\n"
              "uses: default main.B.m, fn main.count\n");
    EXPECT_EQ(printed(made, "B.m", {.spans = false, .work = true}),
              "default main.B.m\n"
              "  local $ret: u8\n"
              "b0:\n"
              "  %1: u8 = default main.A.n\n"
              "  begin %2\n"
              "  %2: A = aggregate main.A { n: %1 }\n"
              "  %3: A = borrow read %2\n"
              "  %4: u8 = call main.size(%3)\n"
              "  init $ret = %4\n"
              "  end-scope %2\n"
              "  jump c1\n"
              "c1:\n"
              "  return\n"
              "work: nodes 2, blocks 2, instructions 7, temporaries 4\n"
              "uses: default main.A.n, fn main.size\n");
}

// The type of a default that depends on a type parameter is not given for an instance.
TEST(FlowAggregate, ADefaultOfAnInstanceHasAnOpenType) {
    const Lowered made = lowered_main("struct Slot<T> { item: Option<T> = .none, n: u8 = 0 }\n"
                                      "fn f() {\n"
                                      "    let s: Slot<u8> = Slot {}\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  local s: Slot<u8>\n"
                                  "b0:\n"
                                  "  begin s\n"
                                  "  begin %1\n"
                                  "  %1: ? = default main.Slot.item\n"
                                  "  %2: u8 = default main.Slot.n\n"
                                  "  begin %3\n"
                                  "  %3: Slot<u8> = aggregate main.Slot { item: %1, n: %2 }\n"
                                  "  init s = %3\n"
                                  "  end-scope %3\n"
                                  "  end-scope %1\n"
                                  "  jump c2\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope s\n"
                                  "  jump c1\n");
}

TEST(FlowAggregate, FieldsElementsAndPayloadsAreTransferSites) {
    const Lowered made = lowered_main("struct Wrap { data: Buffer<u8> }\n"
                                      "fn f(take a: Buffer<u8>, take b: Buffer<u8>, "
                                      "take c: Buffer<u8>) {\n"
                                      "    let w = Wrap { data: a }\n"
                                      "    let x = [b]\n"
                                      "    let y: Option<Buffer<u8>> = .some(c)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param take a: Buffer<u8>\n"
                                  "  param take b: Buffer<u8>\n"
                                  "  param take c: Buffer<u8>\n"
                                  "  local w: Wrap\n"
                                  "  local x: [Buffer<u8>; 1]\n"
                                  "  local y: Option<Buffer<u8>>\n"
                                  "b0:\n"
                                  "  begin a\n"
                                  "  begin b\n"
                                  "  begin c\n"
                                  "  begin w\n"
                                  "  begin %1\n"
                                  "  %1: Buffer<u8> = move a\n"
                                  "  begin %2\n"
                                  "  %2: Wrap = aggregate main.Wrap { data: %1 }\n"
                                  "  init w = %2\n"
                                  "  end-scope %2\n"
                                  "  end-scope %1\n"
                                  "  begin x\n"
                                  "  begin %3\n"
                                  "  %3: Buffer<u8> = move b\n"
                                  "  begin %4\n"
                                  "  %4: [Buffer<u8>; 1] = aggregate [%3]\n"
                                  "  init x = %4\n"
                                  "  end-scope %4\n"
                                  "  end-scope %3\n"
                                  "  begin y\n"
                                  "  begin %5\n"
                                  "  %5: Buffer<u8> = move c\n"
                                  "  begin %6\n"
                                  "  %6: Option<Buffer<u8>> = aggregate .some(%5)\n"
                                  "  init y = %6\n"
                                  "  end-scope %6\n"
                                  "  end-scope %5\n"
                                  "  jump c7\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope a\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope b\n"
                                  "  jump c2\n"
                                  "c4:\n"
                                  "  end-scope c\n"
                                  "  jump c3\n"
                                  "c5:\n"
                                  "  end-scope w\n"
                                  "  jump c4\n"
                                  "c6:\n"
                                  "  end-scope x\n"
                                  "  jump c5\n"
                                  "c7:\n"
                                  "  end-scope y\n"
                                  "  jump c6\n");
}

TEST(FlowAggregate, SpreadsAreNotConsumed) {
    const Lowered made = lowered_main("fn pair() -> [u8; 2] => [1, 2]\n"
                                      "fn f() {\n"
                                      "    let a: [u8; 2] = [3, 4]\n"
                                      "    let b = [..a, 1]\n"
                                      "    let c = [..pair(), 2]\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  local a: [u8; 2]\n"
                                  "  local b: [u8; 3]\n"
                                  "  local c: [u8; 3]\n"
                                  "b0:\n"
                                  "  begin a\n"
                                  "  %1: u8 = const 3\n"
                                  "  %2: u8 = const 4\n"
                                  "  begin %3\n"
                                  "  %3: [u8; 2] = aggregate [%1, %2]\n"
                                  "  init a = %3\n"
                                  "  end-scope %3\n"
                                  "  begin b\n"
                                  "  %4: [u8; 2] = borrow read a\n"
                                  "  %5: u8 = const 1\n"
                                  "  begin %6\n"
                                  "  %6: [u8; 3] = aggregate [..%4, %5]\n"
                                  "  init b = %6\n"
                                  "  end-scope %6\n"
                                  "  begin c\n"
                                  "  begin %7\n"
                                  "  %7: [u8; 2] = call main.pair()\n"
                                  "  %8: [u8; 2] = borrow read %7\n"
                                  "  %9: u8 = const 2\n"
                                  "  begin %10\n"
                                  "  %10: [u8; 3] = aggregate [..%8, %9]\n"
                                  "  init c = %10\n"
                                  "  end-scope %10\n"
                                  "  end-scope %7\n"
                                  "  jump c4\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope a\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope b\n"
                                  "  jump c2\n"
                                  "c4:\n"
                                  "  end-scope c\n"
                                  "  jump c3\n");
    EXPECT_EQ(trace(made, "f", {}),
              (std::vector<std::string>{"consume %1", "consume %2", "write a", "consume %3",
                                        "end %3", "consume %5", "write b", "consume %6", "end %6",
                                        "call main.pair", "consume %9", "write c", "consume %10",
                                        "end %10", "end %7", "end c", "end b", "end a"}));
}

TEST(FlowAggregate, StaticViews) {
    const Lowered made = lowered_main("fn peek_view(v: View<u8>) {}\n"
                                      "fn f(arr: [u8; 3]) {\n"
                                      "    peek_view([1, 2, 3])\n"
                                      "    peek_view(arr)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param arr: [u8; 3]\n"
                                  "b0:\n"
                                  "  %1: View<u8> = static [3]\n"
                                  "  call main.peek_view(%1)\n"
                                  "  %2: View<u8> = view read arr\n"
                                  "  call main.peek_view(%2)\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

// Through parentheses and negation, nested and empty; every node of the literal is counted.
TEST(FlowAggregate, AStaticViewHasNoOwner) {
    const Lowered made = lowered_main("fn empty() -> View<u8> => []\n"
                                      "fn signed() -> View<i8> {\n"
                                      "    return ([-1, (2)])\n"
                                      "}\n"
                                      "fn nested() -> View<[u8; 2]> => [[1, 2], [3, 4]]\n");
    EXPECT_EQ(printed(made, "empty"), "fn main.empty\n"
                                      "  local $ret: View<u8>\n"
                                      "b0:\n"
                                      "  %1: View<u8> = static [0]\n"
                                      "  init $ret = %1\n"
                                      "  jump c1\n"
                                      "c1:\n"
                                      "  return\n");
    EXPECT_EQ(printed(made, "signed", {.spans = false, .work = true}),
              "fn main.signed\n"
              "  local $ret: View<i8>\n"
              "b0:\n"
              "  %1: View<i8> = static [2]\n"
              "  init $ret = %1\n"
              "  jump c1\n"
              "c1:\n"
              "  return\n"
              "work: nodes 8, blocks 2, instructions 2, temporaries 1\n"
              "uses: none\n");
    EXPECT_EQ(printed(made, "nested", {.spans = false, .work = true}),
              "fn main.nested\n"
              "  local $ret: View<[u8; 2]>\n"
              "b0:\n"
              "  %1: View<[u8; 2]> = static [2]\n"
              "  init $ret = %1\n"
              "  jump c1\n"
              "c1:\n"
              "  return\n"
              "work: nodes 7, blocks 2, instructions 2, temporaries 1\n"
              "uses: none\n");
}

// An element that is no literal gives the array an owner, and a ViewMut is never of static data.
TEST(FlowAggregate, OtherArraysAreViewedInATemporary) {
    const Lowered made = lowered_main("const LIMIT: u8 = 9\n"
                                      "fn fill(edit v: ViewMut<u8>) {}\n"
                                      "fn f(n: u8) {\n"
                                      "    let a: View<u8> = [n]\n"
                                      "    let b: View<u8> = [LIMIT]\n"
                                      "    fill([1])\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param n: u8\n"
                                  "  local a: View<u8>\n"
                                  "  local b: View<u8>\n"
                                  "b0:\n"
                                  "  begin a\n"
                                  "  %1: u8 = copy n\n"
                                  "  begin %2\n"
                                  "  %2: [u8; 1] = aggregate [%1]\n"
                                  "  %3: View<u8> = view read %2\n"
                                  "  init a = %3\n"
                                  "  end-scope %2\n"
                                  "  begin b\n"
                                  "  %4: u8 = const main.LIMIT\n"
                                  "  begin %5\n"
                                  "  %5: [u8; 1] = aggregate [%4]\n"
                                  "  %6: View<u8> = view read %5\n"
                                  "  init b = %6\n"
                                  "  end-scope %5\n"
                                  "  %7: u8 = const 1\n"
                                  "  begin %8\n"
                                  "  %8: [u8; 1] = aggregate [%7]\n"
                                  "  %9: ViewMut<u8> = view edit %8\n"
                                  "  call main.fill(%9)\n"
                                  "  end-scope %8\n"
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

TEST(FlowAggregate, CasesWithAndWithoutPayloads) {
    const Lowered made = lowered_main("enum Light { on, off }\n"
                                      "enum Shape { dot, worse(u8), holds(u8, Buffer<u8>) }\n"
                                      "fn f(n: u8, take b: Buffer<u8>) {\n"
                                      "    let a: Light = .off\n"
                                      "    let c = Light.on\n"
                                      "    let d: Option<u8> = .some(n)\n"
                                      "    let e = Shape.worse(n)\n"
                                      "    let g: Shape = .holds(1, b)\n"
                                      "    let h: Option<u8> = Option.none\n"
                                      "}\n"
                                      "fn done() -> Result<void, AllocError> => .ok()\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param n: u8\n"
                                  "  param take b: Buffer<u8>\n"
                                  "  local a: Light\n"
                                  "  local c: Light\n"
                                  "  local d: Option<u8>\n"
                                  "  local e: Shape\n"
                                  "  local g: Shape\n"
                                  "  local h: Option<u8>\n"
                                  "b0:\n"
                                  "  begin b\n"
                                  "  begin a\n"
                                  "  %1: Light = aggregate main.Light.off\n"
                                  "  init a = %1\n"
                                  "  begin c\n"
                                  "  %2: Light = aggregate main.Light.on\n"
                                  "  init c = %2\n"
                                  "  begin d\n"
                                  "  %3: u8 = copy n\n"
                                  "  %4: Option<u8> = aggregate .some(%3)\n"
                                  "  init d = %4\n"
                                  "  begin e\n"
                                  "  %5: u8 = copy n\n"
                                  "  begin %6\n"
                                  "  %6: Shape = aggregate main.Shape.worse(%5)\n"
                                  "  init e = %6\n"
                                  "  end-scope %6\n"
                                  "  begin g\n"
                                  "  %7: u8 = const 1\n"
                                  "  begin %8\n"
                                  "  %8: Buffer<u8> = move b\n"
                                  "  begin %9\n"
                                  "  %9: Shape = aggregate main.Shape.holds(%7, %8)\n"
                                  "  init g = %9\n"
                                  "  end-scope %9\n"
                                  "  end-scope %8\n"
                                  "  begin h\n"
                                  "  %10: Option<u8> = aggregate .none\n"
                                  "  init h = %10\n"
                                  "  jump c8\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope b\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope a\n"
                                  "  jump c2\n"
                                  "c4:\n"
                                  "  end-scope c\n"
                                  "  jump c3\n"
                                  "c5:\n"
                                  "  end-scope d\n"
                                  "  jump c4\n"
                                  "c6:\n"
                                  "  end-scope e\n"
                                  "  jump c5\n"
                                  "c7:\n"
                                  "  end-scope g\n"
                                  "  jump c6\n"
                                  "c8:\n"
                                  "  end-scope h\n"
                                  "  jump c7\n");
    EXPECT_EQ(printed(made, "done"), "fn main.done\n"
                                     "  local $ret: Result<void, AllocError>\n"
                                     "b0:\n"
                                     "  %1: Result<void, AllocError> = aggregate .ok\n"
                                     "  init $ret = %1\n"
                                     "  jump c1\n"
                                     "c1:\n"
                                     "  return\n");
}

// What is expected of a field of an instance depends on a type parameter. A case that the tables
// then do not name is marked; one that they name keeps its name, and only its type is open.
TEST(FlowAggregate, ACaseThatTheTablesLeaveOpenIsNamedAsWritten) {
    const Lowered made = lowered_main("enum Pick<T> { idle, took(T) }\n"
                                      "struct Box<T> { a: Option<T>, b: Option<T>, c: T, d: T }\n"
                                      "fn f(n: u8) {\n"
                                      "    let x: Box<u8> = Box { a: .some(n), b: Option.none, "
                                      "c: Pick.idle, d: .idle }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"),
              "fn main.f\n"
              "  param n: u8\n"
              "  local x: Box<u8>\n"
              "b0:\n"
              "  begin x\n"
              "  %1: u8 = copy n\n"
              "  begin %2\n"
              "  %2: ? = aggregate case? .some(%1)\n"
              "  begin %3\n"
              "  %3: ? = aggregate case? .none\n"
              "  begin %4\n"
              "  %4: ? = aggregate main.Pick.idle\n"
              "  begin %5\n"
              "  %5: ? = aggregate case? .idle\n"
              "  begin %6\n"
              "  %6: Box<u8> = aggregate main.Box { a: %2, b: %3, c: %4, d: %5 }\n"
              "  init x = %6\n"
              "  end-scope %6\n"
              "  end-scope %5\n"
              "  end-scope %4\n"
              "  end-scope %3\n"
              "  end-scope %2\n"
              "  jump c2\n"
              "c1:\n"
              "  return\n"
              "c2:\n"
              "  end-scope x\n"
              "  jump c1\n");
}

TEST(FlowAggregate, ALiteralOfATypeParameterNamesNoStruct) {
    const Lowered made = lowered_main("fn f<T>() {\n"
                                      "    _ = T { v: 1 }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "b0:\n"
                                  "  begin %1\n"
                                  "  %1: ? = const 1\n"
                                  "  begin %2\n"
                                  "  %2: ? = aggregate ? { v: %1 }\n"
                                  "  end-scope %2\n"
                                  "  end-scope %1\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

TEST(FlowAggregate, ACaseAtTheHeadOfAPathIsTheReceiver) {
    const Lowered made = lowered_main("enum Light { on, off }\n"
                                      "enum Shape { dot, worse(u8) }\n"
                                      "interface Code { fn code() -> u8 }\n"
                                      "impl Code for Light {\n"
                                      "    fn code() -> u8 => 1\n"
                                      "}\n"
                                      "impl Code for Shape {\n"
                                      "    fn code() -> u8 => 2\n"
                                      "}\n"
                                      "fn f() {\n"
                                      "    let a = Light.on.code()\n"
                                      "    let b = Shape.dot.code()\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  local a: u8\n"
                                  "  local b: u8\n"
                                  "b0:\n"
                                  "  begin a\n"
                                  "  %1: Light = aggregate main.Light.on\n"
                                  "  %2: u8 = call main.Light.code(%1)\n"
                                  "  init a = %2\n"
                                  "  begin b\n"
                                  "  begin %3\n"
                                  "  %3: Shape = aggregate main.Shape.dot\n"
                                  "  %4: Shape = borrow read %3\n"
                                  "  %5: u8 = call main.Shape.code(%4)\n"
                                  "  init b = %5\n"
                                  "  end-scope %3\n"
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

}  // namespace
