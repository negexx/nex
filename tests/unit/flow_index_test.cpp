// The lowering of indexing, ranges and assignment: each golden and each trace is written from its
// source by hand, and every lowered graph verifies (flow_fixture::lowered).
#include "flow_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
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

// The base is borrowed first, and the old element is read after the check and before the call.
TEST(FlowIndex, ACompoundIndexedWrite) {
    const Lowered made = lowered_main("fn first(p: Buffer<u8>) -> u8 => 0\n"
                                      "fn bump(edit p: Buffer<u8>) { p[0] += first(p) }\n");
    EXPECT_EQ(printed(made, "bump"), "fn main.bump\n"
                                     "  param edit p: Buffer<u8>\n"
                                     "b0:\n"
                                     "  %1: Buffer<u8> = borrow edit p\n"
                                     "  %2: usize = const 0\n"
                                     "  %3: usize = len %1\n"
                                     "  check-index %2, %3\n"
                                     "  %4: u8 = copy %1[%2]\n"
                                     "  %5: Buffer<u8> = borrow read p\n"
                                     "  %6: u8 = call main.first(%5)\n"
                                     "  %7: u8 = add %4, %6\n"
                                     "  store %1[%2] = %7\n"
                                     "  jump c1\n"
                                     "c1:\n"
                                     "  return\n");
}

// The order of the owner's cases: the loan of the base is there before the call that conflicts.
TEST(FlowIndex, TheBaseLoanPrecedesTheConflictingBorrow) {
    const Lowered made = lowered_main("fn clear_and_byte(edit packet: Buffer<u8>) -> u8 => 0\n"
                                      "fn empty_index(edit packet: Buffer<u8>) -> usize => 0\n"
                                      "fn in_value(edit p: Buffer<u8>) {\n"
                                      "    p[0] = clear_and_byte(p)\n"
                                      "}\n"
                                      "fn in_index(edit p: Buffer<u8>) {\n"
                                      "    p[empty_index(p)] = 1\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "in_value"), "fn main.in_value\n"
                                         "  param edit p: Buffer<u8>\n"
                                         "b0:\n"
                                         "  %1: Buffer<u8> = borrow edit p\n"
                                         "  %2: usize = const 0\n"
                                         "  %3: usize = len %1\n"
                                         "  check-index %2, %3\n"
                                         "  %4: Buffer<u8> = borrow edit p\n"
                                         "  %5: u8 = call main.clear_and_byte(%4)\n"
                                         "  store %1[%2] = %5\n"
                                         "  jump c1\n"
                                         "c1:\n"
                                         "  return\n");
    EXPECT_EQ(printed(made, "in_index"), "fn main.in_index\n"
                                         "  param edit p: Buffer<u8>\n"
                                         "b0:\n"
                                         "  %1: Buffer<u8> = borrow edit p\n"
                                         "  %2: Buffer<u8> = borrow edit p\n"
                                         "  %3: usize = call main.empty_index(%2)\n"
                                         "  %4: usize = len %1\n"
                                         "  check-index %3, %4\n"
                                         "  %5: u8 = const 1\n"
                                         "  store %1[%3] = %5\n"
                                         "  jump c1\n"
                                         "c1:\n"
                                         "  return\n");
}

TEST(FlowIndex, EachIndexIsEvaluatedOnce) {
    const Lowered made = lowered_main("fn idx(p: Buffer<u8>) -> usize => 0\n"
                                      "fn lo(v: View<u8>) -> usize => 0\n"
                                      "fn hi(v: View<u8>) -> usize => 0\n"
                                      "fn plain(edit p: Buffer<u8>) { p[idx(p)] = 1 }\n"
                                      "fn compound(edit p: Buffer<u8>) { p[idx(p)] += 1 }\n"
                                      "fn range(v: View<u8>) { let part = v[lo(v)..hi(v)] }\n");
    EXPECT_EQ(std::ranges::count(trace(made, "plain", {}), "call main.idx"), 1);
    EXPECT_EQ(std::ranges::count(trace(made, "compound", {}), "call main.idx"), 1);
    const Events events = trace(made, "range", {});
    EXPECT_EQ(std::ranges::count(events, "call main.lo"), 1);
    EXPECT_EQ(std::ranges::count(events, "call main.hi"), 1);
    // The lower bound first.
    EXPECT_LT(std::ranges::find(events, "call main.lo"), std::ranges::find(events, "call main.hi"));
}

// A missing lower bound is 0 and a missing upper one the length. A from-end bound subtracts from
// the length of the borrowed base.
TEST(FlowIndex, RangeForms) {
    const Lowered made = lowered_main("fn f(v: View<u8>) {\n"
                                      "    let a = v[..]\n"
                                      "    let b = v[1..]\n"
                                      "    let c = v[..^1]\n"
                                      "    let d = v[^2..^1]\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param v: View<u8>\n"
                                  "  local a: View<u8>\n"
                                  "  local b: View<u8>\n"
                                  "  local c: View<u8>\n"
                                  "  local d: View<u8>\n"
                                  "b0:\n"
                                  "  begin a\n"
                                  "  %1: View<u8> = borrow read v\n"
                                  "  %2: usize = len %1\n"
                                  "  %3: usize = const 0\n"
                                  "  check-range %3, %2, %2\n"
                                  "  %4: View<u8> = subview %1[%3..%2]\n"
                                  "  init a = %4\n"
                                  "  begin b\n"
                                  "  %5: View<u8> = borrow read v\n"
                                  "  %6: usize = const 1\n"
                                  "  %7: usize = len %5\n"
                                  "  check-range %6, %7, %7\n"
                                  "  %8: View<u8> = subview %5[%6..%7]\n"
                                  "  init b = %8\n"
                                  "  begin c\n"
                                  "  %9: View<u8> = borrow read v\n"
                                  "  %10: usize = const 1\n"
                                  "  %11: usize = len %9\n"
                                  "  %12: usize = const 0\n"
                                  "  %13: usize = sub %11, %10\n"
                                  "  check-range %12, %13, %11\n"
                                  "  %14: View<u8> = subview %9[%12..%13]\n"
                                  "  init c = %14\n"
                                  "  begin d\n"
                                  "  %15: View<u8> = borrow read v\n"
                                  "  %16: usize = const 2\n"
                                  "  %17: usize = const 1\n"
                                  "  %18: usize = len %15\n"
                                  "  %19: usize = sub %18, %16\n"
                                  "  %20: usize = sub %18, %17\n"
                                  "  check-range %19, %20, %18\n"
                                  "  %21: View<u8> = subview %15[%19..%20]\n"
                                  "  init d = %21\n"
                                  "  jump c5\n"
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
                                  "  end-scope d\n"
                                  "  jump c4\n");
}

TEST(FlowIndex, AnIndexFromTheEndSubtractsFromTheLength) {
    const Lowered made = lowered_main("fn last(v: View<u8>) -> u8 => v[^1]\n");
    EXPECT_EQ(printed(made, "last"), "fn main.last\n"
                                     "  param v: View<u8>\n"
                                     "  local $ret: u8\n"
                                     "b0:\n"
                                     "  %1: View<u8> = borrow read v\n"
                                     "  %2: usize = const 1\n"
                                     "  %3: usize = len %1\n"
                                     "  %4: usize = sub %3, %2\n"
                                     "  check-index %4, %3\n"
                                     "  %5: u8 = copy %1[%4]\n"
                                     "  init $ret = %5\n"
                                     "  jump c1\n"
                                     "c1:\n"
                                     "  return\n");
}

// A read borrows each base to read, one level after another. The length of an element borrows it.
TEST(FlowIndex, ReadingAnElement) {
    const Lowered made = lowered_main("fn f(grid: [[u8; 2]; 2]) {\n"
                                      "    _ = grid[1][0]\n"
                                      "    let n = grid[0].len\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param grid: [[u8; 2]; 2]\n"
                                  "  local n: usize\n"
                                  "b0:\n"
                                  "  %1: [[u8; 2]; 2] = borrow read grid\n"
                                  "  %2: usize = const 1\n"
                                  "  %3: usize = len %1\n"
                                  "  check-index %2, %3\n"
                                  "  %4: [u8; 2] = borrow read %1[%2]\n"
                                  "  %5: usize = const 0\n"
                                  "  %6: usize = len %4\n"
                                  "  check-index %5, %6\n"
                                  "  %7: u8 = copy %4[%5]\n"
                                  "  begin n\n"
                                  "  %8: [[u8; 2]; 2] = borrow read grid\n"
                                  "  %9: usize = const 0\n"
                                  "  %10: usize = len %8\n"
                                  "  check-index %9, %10\n"
                                  "  %11: [u8; 2] = borrow read %8[%9]\n"
                                  "  %12: usize = len %11\n"
                                  "  init n = %12\n"
                                  "  jump c2\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope n\n"
                                  "  jump c1\n");
}

// A field of an element, plain or in parentheses, an edit argument and an element of an element:
// each base is borrowed to edit.
TEST(FlowIndex, AWriteBorrowsEveryBaseToEdit) {
    const Lowered made =
        lowered_main("struct P { n: u8 }\n"
                     "fn bump(edit x: u8) {}\n"
                     "fn f(edit a: [P; 2], edit b: [u8; 2], edit g: [[u8; 2]; 2]) {\n"
                     "    a[0].n = 1\n"
                     "    bump(b[1])\n"
                     "    g[0][1] = 2\n"
                     "    (a[1]).n = 3\n"
                     "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param edit a: [P; 2]\n"
                                  "  param edit b: [u8; 2]\n"
                                  "  param edit g: [[u8; 2]; 2]\n"
                                  "b0:\n"
                                  "  %1: [P; 2] = borrow edit a\n"
                                  "  %2: usize = const 0\n"
                                  "  %3: usize = len %1\n"
                                  "  check-index %2, %3\n"
                                  "  %4: u8 = const 1\n"
                                  "  store %1[%2].n = %4\n"
                                  "  %5: [u8; 2] = borrow edit b\n"
                                  "  %6: usize = const 1\n"
                                  "  %7: usize = len %5\n"
                                  "  check-index %6, %7\n"
                                  "  %8: u8 = borrow edit %5[%6]\n"
                                  "  call main.bump(%8)\n"
                                  "  %9: [[u8; 2]; 2] = borrow edit g\n"
                                  "  %10: usize = const 0\n"
                                  "  %11: usize = len %9\n"
                                  "  check-index %10, %11\n"
                                  "  %12: [u8; 2] = borrow edit %9[%10]\n"
                                  "  %13: usize = const 1\n"
                                  "  %14: usize = len %12\n"
                                  "  check-index %13, %14\n"
                                  "  %15: u8 = const 2\n"
                                  "  store %12[%13] = %15\n"
                                  "  %16: [P; 2] = borrow edit a\n"
                                  "  %17: usize = const 1\n"
                                  "  %18: usize = len %16\n"
                                  "  check-index %17, %18\n"
                                  "  %19: u8 = const 3\n"
                                  "  store %16[%17].n = %19\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

// An exclusive view grants writes, so what it is formed of is borrowed to edit: a range of a
// ViewMut, and an element that is viewed as one.
TEST(FlowIndex, AnExclusiveViewBorrowsItsBaseToEdit) {
    const Lowered made = lowered_main("fn f(edit v: ViewMut<u8>, edit g: [[u8; 2]; 2]) {\n"
                                      "    let part = v[1..]\n"
                                      "    let row: ViewMut<u8> = g[0]\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param edit v: ViewMut<u8>\n"
                                  "  param edit g: [[u8; 2]; 2]\n"
                                  "  local part: ViewMut<u8>\n"
                                  "  local row: ViewMut<u8>\n"
                                  "b0:\n"
                                  "  begin part\n"
                                  "  %1: ViewMut<u8> = borrow edit v\n"
                                  "  %2: usize = const 1\n"
                                  "  %3: usize = len %1\n"
                                  "  check-range %2, %3, %3\n"
                                  "  %4: ViewMut<u8> = subview %1[%2..%3]\n"
                                  "  init part = %4\n"
                                  "  begin row\n"
                                  "  %5: [[u8; 2]; 2] = borrow edit g\n"
                                  "  %6: usize = const 0\n"
                                  "  %7: usize = len %5\n"
                                  "  check-index %6, %7\n"
                                  "  %8: ViewMut<u8> = view edit %5[%6]\n"
                                  "  init row = %8\n"
                                  "  jump c3\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope part\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope row\n"
                                  "  jump c2\n");
}

// A range of an owner that is converted to a ViewMut is a subview of that type, of a base that is
// borrowed to edit. No view is formed of the subview.
TEST(FlowIndex, ARangeOfAnOwnerAsAViewMut) {
    const Lowered made = lowered_main("fn fill(edit v: ViewMut<u8>) {}\n"
                                      "fn f(edit p: Buffer<u8>, edit a: [u8; 4]) {\n"
                                      "    fill(p[1..])\n"
                                      "    fill(a[..2])\n"
                                      "    let w: ViewMut<u8> = p[1..]\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param edit p: Buffer<u8>\n"
                                  "  param edit a: [u8; 4]\n"
                                  "  local w: ViewMut<u8>\n"
                                  "b0:\n"
                                  "  %1: Buffer<u8> = borrow edit p\n"
                                  "  %2: usize = const 1\n"
                                  "  %3: usize = len %1\n"
                                  "  check-range %2, %3, %3\n"
                                  "  %4: ViewMut<u8> = subview %1[%2..%3]\n"
                                  "  call main.fill(%4)\n"
                                  "  %5: [u8; 4] = borrow edit a\n"
                                  "  %6: usize = const 2\n"
                                  "  %7: usize = len %5\n"
                                  "  %8: usize = const 0\n"
                                  "  check-range %8, %6, %7\n"
                                  "  %9: ViewMut<u8> = subview %5[%8..%6]\n"
                                  "  call main.fill(%9)\n"
                                  "  begin w\n"
                                  "  %10: Buffer<u8> = borrow edit p\n"
                                  "  %11: usize = const 1\n"
                                  "  %12: usize = len %10\n"
                                  "  check-range %11, %12, %12\n"
                                  "  %13: ViewMut<u8> = subview %10[%11..%12]\n"
                                  "  init w = %13\n"
                                  "  jump c2\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope w\n"
                                  "  jump c1\n");
}

// The checker records the conversion on the parentheses, and the range in them is formed the same.
TEST(FlowIndex, ARangeInParenthesesAsAViewMut) {
    const Lowered made = lowered_main("fn fill(edit v: ViewMut<u8>) {}\n"
                                      "fn f(edit p: Buffer<u8>) {\n"
                                      "    fill((p[1..]))\n"
                                      "    let w: ViewMut<u8> = ((p[1..]))\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param edit p: Buffer<u8>\n"
                                  "  local w: ViewMut<u8>\n"
                                  "b0:\n"
                                  "  %1: Buffer<u8> = borrow edit p\n"
                                  "  %2: usize = const 1\n"
                                  "  %3: usize = len %1\n"
                                  "  check-range %2, %3, %3\n"
                                  "  %4: ViewMut<u8> = subview %1[%2..%3]\n"
                                  "  call main.fill(%4)\n"
                                  "  begin w\n"
                                  "  %5: Buffer<u8> = borrow edit p\n"
                                  "  %6: usize = const 1\n"
                                  "  %7: usize = len %5\n"
                                  "  check-range %6, %7, %7\n"
                                  "  %8: ViewMut<u8> = subview %5[%6..%7]\n"
                                  "  init w = %8\n"
                                  "  jump c2\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope w\n"
                                  "  jump c1\n");
}

// A range that stays a View, a range of a ViewMut, which is one already, and an element in
// parentheses, which is viewed.
TEST(FlowIndex, OtherViewsAreFormedAsBefore) {
    const Lowered made = lowered_main("fn fill(edit v: ViewMut<u8>) {}\n"
                                      "fn see(v: View<u8>) {}\n"
                                      "fn f(edit p: Buffer<u8>, edit m: ViewMut<u8>,\n"
                                      "     edit g: [[u8; 2]; 2]) {\n"
                                      "    see(p[1..])\n"
                                      "    see((p[1..]))\n"
                                      "    fill(m[1..])\n"
                                      "    fill((g[0]))\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param edit p: Buffer<u8>\n"
                                  "  param edit m: ViewMut<u8>\n"
                                  "  param edit g: [[u8; 2]; 2]\n"
                                  "b0:\n"
                                  "  %1: Buffer<u8> = borrow read p\n"
                                  "  %2: usize = const 1\n"
                                  "  %3: usize = len %1\n"
                                  "  check-range %2, %3, %3\n"
                                  "  %4: View<u8> = subview %1[%2..%3]\n"
                                  "  call main.see(%4)\n"
                                  "  %5: Buffer<u8> = borrow read p\n"
                                  "  %6: usize = const 1\n"
                                  "  %7: usize = len %5\n"
                                  "  check-range %6, %7, %7\n"
                                  "  %8: View<u8> = subview %5[%6..%7]\n"
                                  "  call main.see(%8)\n"
                                  "  %9: ViewMut<u8> = borrow edit m\n"
                                  "  %10: usize = const 1\n"
                                  "  %11: usize = len %9\n"
                                  "  check-range %10, %11, %11\n"
                                  "  %12: ViewMut<u8> = subview %9[%10..%11]\n"
                                  "  %13: ViewMut<u8> = borrow edit %12\n"
                                  "  call main.fill(%13)\n"
                                  "  %14: [[u8; 2]; 2] = borrow edit g\n"
                                  "  %15: usize = const 0\n"
                                  "  %16: usize = len %14\n"
                                  "  check-index %15, %16\n"
                                  "  %17: ViewMut<u8> = view edit %14[%15]\n"
                                  "  call main.fill(%17)\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

// clear edits its receiver, so every base of it is borrowed to edit.
TEST(FlowIndex, TheBaseOfAReceiverIsTakenAsTheMethodTakesIt) {
    const Lowered made = lowered_main("fn f(edit g: [Buffer<u8>; 2]) {\n"
                                      "    g[0].clear()\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param edit g: [Buffer<u8>; 2]\n"
                                  "b0:\n"
                                  "  %1: [Buffer<u8>; 2] = borrow edit g\n"
                                  "  %2: usize = const 0\n"
                                  "  %3: usize = len %1\n"
                                  "  check-index %2, %3\n"
                                  "  %4: Buffer<u8> = borrow edit %1[%2]\n"
                                  "  call Buffer.clear(%4)\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

// A receiver of open type has no known mode, so neither is how its base is taken.
TEST(FlowIndex, TheBaseOfAnOpenReceiverIsOpen) {
    const Lowered made = lowered_main("fn f<T>(edit g: [T; 2]) {\n"
                                      "    g[0].clear()\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param edit g: [T; 2]\n"
                                  "b0:\n"
                                  "  begin %1\n"
                                  "  %1: [T; 2] = access? g\n"
                                  "  %2: usize = const 0\n"
                                  "  %3: usize = len %1\n"
                                  "  check-index %2, %3\n"
                                  "  begin %4\n"
                                  "  %4: T = access? %1[%2]\n"
                                  "  begin %5\n"
                                  "  %5: ? = call? clear(%4)\n"
                                  "  end-scope %5\n"
                                  "  end-scope %4\n"
                                  "  end-scope %1\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

// A length is only read, so its base is borrowed to read whatever the length is used for: here an
// operand of a call whose modes are not known, and an edit argument.
TEST(FlowIndex, TheBaseOfALengthIsBorrowedToRead) {
    const Lowered made = lowered_main("fn bump(edit n: usize) {}\n"
                                      "fn f<T>(w: T, edit p: [Buffer<u8>; 2]) {\n"
                                      "    w.write(p[0].len)\n"
                                      "    bump((p[1]).len)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param w: T\n"
                                  "  param edit p: [Buffer<u8>; 2]\n"
                                  "b0:\n"
                                  "  begin %1\n"
                                  "  %1: T = access? w\n"
                                  "  %2: [Buffer<u8>; 2] = borrow read p\n"
                                  "  %3: usize = const 0\n"
                                  "  %4: usize = len %2\n"
                                  "  check-index %3, %4\n"
                                  "  %5: Buffer<u8> = borrow read %2[%3]\n"
                                  "  %6: usize = len %5\n"
                                  "  begin %7\n"
                                  "  %7: ? = call? write(%1, %6)\n"
                                  "  end-scope %7\n"
                                  "  end-scope %1\n"
                                  "  %8: [Buffer<u8>; 2] = borrow read p\n"
                                  "  %9: usize = const 1\n"
                                  "  %10: usize = len %8\n"
                                  "  check-index %9, %10\n"
                                  "  %11: Buffer<u8> = borrow read %8[%9]\n"
                                  "  %12: usize = len %11\n"
                                  "  %13: usize = borrow edit %12\n"
                                  "  call main.bump(%13)\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

// The right side is evaluated first, then the place, and no loan is taken. A compound assignment
// reads the old value first.
TEST(FlowIndex, PlainAssignmentTakesNoLoan) {
    const Lowered made = lowered_main("struct P { f: u8 }\n"
                                      "fn g() -> u8 => 0\n"
                                      "fn make() -> P => make()\n"
                                      "fn h(edit x: P, edit n: u8) {\n"
                                      "    x.f = g()\n"
                                      "    n += 1\n"
                                      "    x.f -= g()\n"
                                      "    make().f = g()\n"
                                      "}\n"
                                      "fn keep(edit slot: Buffer<u8>, take other: Buffer<u8>) {\n"
                                      "    slot = other\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "h"), "fn main.h\n"
                                  "  param edit x: P\n"
                                  "  param edit n: u8\n"
                                  "b0:\n"
                                  "  %1: u8 = call main.g()\n"
                                  "  store x.f = %1\n"
                                  "  %2: u8 = copy n\n"
                                  "  %3: u8 = const 1\n"
                                  "  %4: u8 = add %2, %3\n"
                                  "  store n = %4\n"
                                  "  %5: u8 = copy x.f\n"
                                  "  %6: u8 = call main.g()\n"
                                  "  %7: u8 = sub %5, %6\n"
                                  "  store x.f = %7\n"
                                  "  %8: u8 = call main.g()\n"
                                  "  begin %9\n"
                                  "  %9: P = call main.make()\n"
                                  "  store %9.f = %8\n"
                                  "  end-scope %9\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
    EXPECT_EQ(printed(made, "keep"), "fn main.keep\n"
                                     "  param edit slot: Buffer<u8>\n"
                                     "  param take other: Buffer<u8>\n"
                                     "b0:\n"
                                     "  begin other\n"
                                     "  begin %1\n"
                                     "  %1: Buffer<u8> = move other\n"
                                     "  store slot = %1\n"
                                     "  end-scope %1\n"
                                     "  jump c2\n"
                                     "c1:\n"
                                     "  return\n"
                                     "c2:\n"
                                     "  end-scope other\n"
                                     "  jump c1\n");
}

// An element is a value where a condition or a bound of a loop asks for one.
TEST(FlowIndex, AConditionAndABoundMayIndex) {
    const Lowered made = lowered_main("fn f(flags: [bool; 2]) {\n"
                                      "    if flags[0] {\n"
                                      "    }\n"
                                      "}\n"
                                      "fn g(sizes: [u32; 2]) {\n"
                                      "    for i in sizes[0]..sizes[1] {\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param flags: [bool; 2]\n"
                                  "b0:\n"
                                  "  %1: [bool; 2] = borrow read flags\n"
                                  "  %2: usize = const 0\n"
                                  "  %3: usize = len %1\n"
                                  "  check-index %2, %3\n"
                                  "  %4: bool = copy %1[%2]\n"
                                  "  branch %4 -> b1, b2\n"
                                  "b1:\n"
                                  "  jump b2\n"
                                  "b2:\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
    const std::string graph = printed(made, "g");
    auto blocks = block_lines(graph);
    EXPECT_EQ(
        blocks["b0"],
        (Events{"%1: [u32; 2] = borrow read sizes", "%2: usize = const 0", "%3: usize = len %1",
                "check-index %2, %3", "%4: u32 = copy %1[%2]", "%5: [u32; 2] = borrow read sizes",
                "%6: usize = const 1", "%7: usize = len %5", "check-index %6, %7",
                "%8: u32 = copy %5[%6]", "init $1 = %4", "jump b1"}))
        << graph;
    EXPECT_EQ(blocks["b1"], (Events{"%9: u32 = copy $1", "%10: bool = lt %9, %8",
                                    "branch %10 -> b2 [%9 < %8], b3 [%9 >= %8]"}))
        << graph;
}

}  // namespace
