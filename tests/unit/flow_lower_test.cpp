// The lowering of straight-line bodies: each golden is written from its source by hand, and every
// lowered graph verifies (flow_fixture::lowered).
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis_fixture.hpp"
#include "flow_fixture.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace flow = nex::analysis::flow;

using flow_fixture::block_lines;
using flow_fixture::Lowered;
using flow_fixture::printed;
using flow_fixture::trace;

// The graphs of one module "main".
[[nodiscard]] Lowered lowered_main(std::string text) {
    return flow_fixture::lowered({{.path = "main", .text = std::move(text)}});
}

constexpr std::string_view kAdd{"fn add(a: u8, take b: Vec<u8>) -> u8 {\n"
                                "    let c = a + 1\n"
                                "    consume(take b)\n"
                                "    return c\n"
                                "}\n"
                                "fn consume(take b: Vec<u8>) { }\n"};

constexpr std::string_view kAddGraph{"fn main.add\n"
                                     "  param a: u8\n"
                                     "  param take b: Vec<u8>\n"
                                     "  local $ret: u8\n"
                                     "  local c: u8\n"
                                     "b0:\n"
                                     "  begin b\n"
                                     "  begin c\n"
                                     "  %1: u8 = copy a\n"
                                     "  %2: u8 = const 1\n"
                                     "  %3: u8 = add %1, %2\n"
                                     "  init c = %3\n"
                                     "  begin %4\n"
                                     "  %4: Vec<u8> = move b\n"
                                     "  call main.consume(take %4)\n"
                                     "  end-scope %4\n"
                                     "  %5: u8 = copy c\n"
                                     "  init $ret = %5\n"
                                     "  jump c3\n"
                                     "c1:\n"
                                     "  return\n"
                                     "c2:\n"
                                     "  end-scope b\n"
                                     "  jump c1\n"
                                     "c3:\n"
                                     "  end-scope c\n"
                                     "  jump c2\n"};

TEST(FlowLower, StraightLineCodeIsLeftToRight) {
    const Lowered made = lowered_main(std::string{kAdd});
    EXPECT_EQ(printed(made, "add"), kAddGraph);
    EXPECT_EQ(printed(made, "consume"), "fn main.consume\n"
                                        "  param take b: Vec<u8>\n"
                                        "b0:\n"
                                        "  begin b\n"
                                        "  jump c2\n"
                                        "c1:\n"
                                        "  return\n"
                                        "c2:\n"
                                        "  end-scope b\n"
                                        "  jump c1\n");
}

TEST(FlowLower, ReadArgumentsBorrowAndCopyArgumentsCopy) {
    const Lowered made = lowered_main("fn peek(b: Vec<u8>) {}\n"
                                      "fn count(n: u8) {}\n"
                                      "fn make() -> Vec<u8> => make()\n"
                                      "fn reads(take b: Vec<u8>, n: u8) {\n"
                                      "    peek(b)\n"
                                      "    peek(make())\n"
                                      "    count(n)\n"
                                      "    peek((b))\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "reads"), "fn main.reads\n"
                                      "  param take b: Vec<u8>\n"
                                      "  param n: u8\n"
                                      "b0:\n"
                                      "  begin b\n"
                                      "  %1: Vec<u8> = borrow read b\n"
                                      "  call main.peek(%1)\n"
                                      "  begin %2\n"
                                      "  %2: Vec<u8> = call main.make()\n"
                                      "  %3: Vec<u8> = borrow read %2\n"
                                      "  call main.peek(%3)\n"
                                      "  end-scope %2\n"
                                      "  %4: u8 = copy n\n"
                                      "  call main.count(%4)\n"
                                      "  %5: Vec<u8> = borrow read b\n"
                                      "  call main.peek(%5)\n"
                                      "  jump c2\n"
                                      "c1:\n"
                                      "  return\n"
                                      "c2:\n"
                                      "  end-scope b\n"
                                      "  jump c1\n");
}

TEST(FlowLower, EditArgumentsAndReceivers) {
    const Lowered made = lowered_main("struct Counter {\n"
                                      "    n: u8\n"
                                      "    fn get() -> u8 => n\n"
                                      "    edit fn bump() {}\n"
                                      "    edit fn add(m: u8) {}\n"
                                      "    take fn finish() {}\n"
                                      "}\n"
                                      "fn fill(edit b: Vec<u8>) {}\n"
                                      "fn make() -> Counter => make()\n"
                                      "fn f(edit b: Vec<u8>, take c: Counter) {\n"
                                      "    fill(b)\n"
                                      "    c.bump()\n"
                                      "    c.add(c.n)\n"
                                      "    let x = make().get()\n"
                                      "    c.finish()\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param edit b: Vec<u8>\n"
                                  "  param take c: Counter\n"
                                  "  local x: u8\n"
                                  "b0:\n"
                                  "  begin c\n"
                                  "  %1: Vec<u8> = borrow edit b\n"
                                  "  call main.fill(%1)\n"
                                  "  %2: Counter = borrow edit c\n"
                                  "  call main.Counter.bump(%2)\n"
                                  "  %3: Counter = borrow edit c\n"
                                  "  %4: u8 = copy c.n\n"
                                  "  call main.Counter.add(%3, %4)\n"
                                  "  begin x\n"
                                  "  begin %5\n"
                                  "  %5: Counter = call main.make()\n"
                                  "  %6: Counter = borrow read %5\n"
                                  "  %7: u8 = call main.Counter.get(%6)\n"
                                  "  init x = %7\n"
                                  "  end-scope %5\n"
                                  "  begin %8\n"
                                  "  %8: Counter = move c\n"
                                  "  call main.Counter.finish(take %8)\n"
                                  "  end-scope %8\n"
                                  "  jump c3\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope c\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope x\n"
                                  "  jump c2\n");
}

TEST(FlowLower, ReadAndEditArgumentsAreToldApart) {
    using Mode = flow::ArgumentMode;
    const Lowered made =
        lowered_main("struct Counter {\n"
                     "    n: u8\n"
                     "    fn get() -> u8 => n\n"
                     "    edit fn bump() {}\n"
                     "    take fn finish() {}\n"
                     "}\n"
                     "fn mix(a: Vec<u8>, edit b: Vec<u8>, take c: Vec<u8>, read d: Vec<u8>) {}\n"
                     "fn f(a: Vec<u8>, edit b: Vec<u8>, take c: Vec<u8>, d: Vec<u8>,\n"
                     "     edit x: Counter, take y: Counter) {\n"
                     "    mix(a, b, take c, d)\n"
                     "    let v = x.get()\n"
                     "    x.bump()\n"
                     "    y.finish()\n"
                     "}\n");
    const flow::Graph* graph = flow_fixture::graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    std::vector<std::vector<Mode>> calls;
    for (const flow::Block& block : graph->blocks) {
        for (const flow::Instruction& instruction : block.instructions) {
            if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
                std::vector<Mode>& modes = calls.emplace_back();
                for (const flow::Argument& argument : call->arguments) {
                    modes.push_back(argument.mode);
                }
            }
        }
    }
    EXPECT_EQ(calls,
              (std::vector<std::vector<Mode>>{{Mode::read, Mode::edit, Mode::take, Mode::read},
                                              {Mode::read},
                                              {Mode::edit},
                                              {Mode::take}}));
}

// The origin of the callee as a place among the arguments of the call: the receiver comes first,
// and what gives no value has no place. A result that holds no view has none.
TEST(FlowLower, ACallNamesTheArgumentThatItsResultIsBorrowedFrom) {
    using Origins = std::vector<std::optional<std::uint32_t>>;
    constexpr std::string_view kCallees{
        "struct Frame {\n"
        "    b: Vec<u8>\n"
        "    fn all() -> View<u8> { return b }\n"
        "    fn size() -> usize { return b.len }\n"
        "    fn pick(n: u8, v: View<u8>) -> View<u8> from v { return v }\n"
        "    fn skip(x: void, v: View<u8>) -> View<u8> from v { return v }\n"
        "    static fn of(n: u8, v: View<u8>) -> View<u8> { return v }\n"
        "}\n"
        "interface Named {\n    fn name() -> str\n"
        "    static fn of(n: u8, v: View<u8>) -> View<u8>\n}\n"
        "fn nothing() { }\n"
        "fn first(v: View<u8>, n: u8) -> View<u8> { return v }\n"
        "fn last(x: void, n: u8, v: View<u8>) -> Option<View<u8>> { return .some(v) }\n"
        "fn fixed(n: u8) -> str { return \"\" }\n"};

    struct Call {
        std::string_view text;
        Origins expected;
    };

    for (const auto& [text, expected] : {
             Call{.text = "first(v, 1)", .expected = {0}},
             Call{.text = "last(nothing(), 1, v)", .expected = {std::nullopt, 1}},
             Call{.text = "fixed(1)", .expected = {std::nullopt}},
             Call{.text = "x.all()", .expected = {0}},
             Call{.text = "x.size()", .expected = {std::nullopt}},
             Call{.text = "x.pick(1, v)", .expected = {2}},
             Call{.text = "x.skip(nothing(), v)", .expected = {std::nullopt, 1}},
             Call{.text = "Frame.of(1, v)", .expected = {1}},
             // Through a constraint, that of the interface.
             Call{.text = "t.name()", .expected = {0}},
             Call{.text = "T.of(1, v)", .expected = {1}},
             // A built-in method borrows from its receiver.
             Call{.text = "s.bytes()", .expected = {0}},
             Call{.text = "vs.get(0)", .expected = {0}},
             Call{.text = "v.get(0)", .expected = {std::nullopt}},
         }) {
        const Lowered made =
            lowered_main(std::format("{}fn f<T: Named>(x: Frame, v: View<u8>, vs: View<View<u8>>,"
                                     " s: str, t: T) {{\n    _ = {}\n}}\n",
                                     kCallees, text));
        const flow::Graph* graph = flow_fixture::graph_of(made, "f");
        ASSERT_NE(graph, nullptr) << text;
        Origins found;
        for (const flow::Block& block : graph->blocks) {
            for (const flow::Instruction& instruction : block.instructions) {
                if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
                    found.push_back(call->origin);
                }
            }
        }
        EXPECT_EQ(found, expected) << text;
    }
}

// The body leaves its one statement, so the exit chain ends what the statement made.
TEST(FlowLower, ExpressionBodiesWriteTheResult) {
    const Lowered made = lowered_main("fn pass(take b: Vec<u8>) -> Vec<u8> => b\n");
    EXPECT_EQ(printed(made, "pass"), "fn main.pass\n"
                                     "  param take b: Vec<u8>\n"
                                     "  local $ret: Vec<u8>\n"
                                     "b0:\n"
                                     "  begin b\n"
                                     "  begin %1\n"
                                     "  %1: Vec<u8> = move b\n"
                                     "  init $ret = %1\n"
                                     "  jump c3\n"
                                     "c1:\n"
                                     "  return\n"
                                     "c2:\n"
                                     "  end-scope b\n"
                                     "  jump c1\n"
                                     "c3:\n"
                                     "  end-scope %1\n"
                                     "  jump c2\n");
}

// Only a var can be assigned again: not a let, a parameter, a loop binding or what the compiler
// makes.
TEST(FlowLower, ABindingRecordsLetOrVar) {
    const Lowered made = lowered_main("fn f(edit n: u8) -> u8 {\n"
                                      "    let a: u8 = 1\n"
                                      "    var b: u8 = 2\n"
                                      "    for i in 0..n {}\n"
                                      "    return a\n"
                                      "}\n");
    const flow::Graph* graph = flow_fixture::graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    std::vector<std::string_view> reassignable;
    for (const flow::Local& local : graph->locals) {
        if (local.reassignable) {
            reassignable.push_back(local.name);
        }
    }
    EXPECT_EQ(reassignable, std::vector<std::string_view>{"b"});
}

TEST(FlowLower, ShadowedNamesAreDistinctLocals) {
    const Lowered made = lowered_main("fn show(n: u8) {}\n"
                                      "fn f(n: u8) {\n"
                                      "    {\n"
                                      "        let n: u8 = 2\n"
                                      "        {\n"
                                      "            let n: u8 = 3\n"
                                      "            show(n)\n"
                                      "        }\n"
                                      "        show(n)\n"
                                      "    }\n"
                                      "    show(n)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param n: u8\n"
                                  "  local n#2: u8\n"
                                  "  local n#3: u8\n"
                                  "b0:\n"
                                  "  begin n#2\n"
                                  "  %1: u8 = const 2\n"
                                  "  init n#2 = %1\n"
                                  "  begin n#3\n"
                                  "  %2: u8 = const 3\n"
                                  "  init n#3 = %2\n"
                                  "  %3: u8 = copy n#3\n"
                                  "  call main.show(%3)\n"
                                  "  end-scope n#3\n"
                                  "  %4: u8 = copy n#2\n"
                                  "  call main.show(%4)\n"
                                  "  end-scope n#2\n"
                                  "  %5: u8 = copy n\n"
                                  "  call main.show(%5)\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
}

TEST(FlowLower, EveryExitEndsTheOpenBindings) {
    const Lowered made = lowered_main("fn f(take b: Vec<u8>) {\n"
                                      "    let x: u8 = 1\n"
                                      "    {\n"
                                      "        let y: u8 = 2\n"
                                      "        return\n"
                                      "    }\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param take b: Vec<u8>\n"
                                  "  local x: u8\n"
                                  "  local y: u8\n"
                                  "b0:\n"
                                  "  begin b\n"
                                  "  begin x\n"
                                  "  %1: u8 = const 1\n"
                                  "  init x = %1\n"
                                  "  begin y\n"
                                  "  %2: u8 = const 2\n"
                                  "  init y = %2\n"
                                  "  jump c4\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope b\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope x\n"
                                  "  jump c2\n"
                                  "c4:\n"
                                  "  end-scope y\n"
                                  "  jump c3\n");
}

TEST(FlowLower, MethodsReadFieldsThroughSelf) {
    const Lowered made = lowered_main("struct Counter {\n"
                                      "    n: u8\n"
                                      "    fn get() -> u8 => n\n"
                                      "    fn named() -> u8 => self.n\n"
                                      "    take fn into() -> Counter => self\n"
                                      "}\n"
                                      "interface Reset {\n"
                                      "    edit fn reset()\n"
                                      "}\n"
                                      "impl Reset for Counter {\n"
                                      "    edit fn reset() {\n"
                                      "        let was = n\n"
                                      "    }\n"
                                      "}\n"
                                      "struct Box<T> {\n"
                                      "    v: T\n"
                                      "    take fn mine() -> T => v\n"
                                      "    take fn other<U>(take b: Box<U>) -> U => b.v\n"
                                      "}\n");
    constexpr std::string_view kBody{"  local $ret: u8\n"
                                     "b0:\n"
                                     "  %1: u8 = copy self.n\n"
                                     "  init $ret = %1\n"
                                     "  jump c1\n"
                                     "c1:\n"
                                     "  return\n"};
    EXPECT_EQ(printed(made, "Counter.get"),
              "fn main.Counter.get\n  param self: Counter\n" + std::string{kBody});
    EXPECT_EQ(printed(made, "Counter.named"),
              "fn main.Counter.named\n  param self: Counter\n" + std::string{kBody});
    EXPECT_EQ(printed(made, "Counter.into"), "fn main.Counter.into\n"
                                             "  param take self: Counter\n"
                                             "  local $ret: Counter\n"
                                             "b0:\n"
                                             "  begin self\n"
                                             "  begin %1\n"
                                             "  %1: Counter = move self\n"
                                             "  init $ret = %1\n"
                                             "  jump c3\n"
                                             "c1:\n"
                                             "  return\n"
                                             "c2:\n"
                                             "  end-scope self\n"
                                             "  jump c1\n"
                                             "c3:\n"
                                             "  end-scope %1\n"
                                             "  jump c2\n");
    EXPECT_EQ(printed(made, "Counter.reset"), "fn main.Counter.reset\n"
                                              "  param edit self: Counter\n"
                                              "  local was: u8\n"
                                              "b0:\n"
                                              "  begin was\n"
                                              "  %1: u8 = copy self.n\n"
                                              "  init was = %1\n"
                                              "  jump c2\n"
                                              "c1:\n"
                                              "  return\n"
                                              "c2:\n"
                                              "  end-scope was\n"
                                              "  jump c1\n");
    EXPECT_EQ(printed(made, "Box.mine"), "fn main.Box.mine\n"
                                         "  param take self: Box<T>\n"
                                         "  local $ret: T\n"
                                         "b0:\n"
                                         "  begin self\n"
                                         "  begin %1\n"
                                         "  %1: T = move self.v\n"
                                         "  init $ret = %1\n"
                                         "  jump c3\n"
                                         "c1:\n"
                                         "  return\n"
                                         "c2:\n"
                                         "  end-scope self\n"
                                         "  jump c1\n"
                                         "c3:\n"
                                         "  end-scope %1\n"
                                         "  jump c2\n");
    EXPECT_EQ(printed(made, "Box.other"), "fn main.Box.other\n"
                                          "  param take self: Box<T>\n"
                                          "  param take b: Box<U>\n"
                                          "  local $ret: U\n"
                                          "b0:\n"
                                          "  begin self\n"
                                          "  begin b\n"
                                          "  begin %1\n"
                                          "  %1: U = move b.v\n"
                                          "  init $ret = %1\n"
                                          "  jump c4\n"
                                          "c1:\n"
                                          "  return\n"
                                          "c2:\n"
                                          "  end-scope self\n"
                                          "  jump c1\n"
                                          "c3:\n"
                                          "  end-scope b\n"
                                          "  jump c2\n"
                                          "c4:\n"
                                          "  end-scope %1\n"
                                          "  jump c3\n");
}

// ADR 0057 row 26: one graph for each block, in the order of the members, whose self is edited.
TEST(FlowLower, ADropBlockIsAGraphOfItsOwnKind) {
    const Lowered made = lowered_main("struct Guard {\n"
                                      "    n: u8 = 1\n"
                                      "    drop {\n"
                                      "        if n == 0 { return }\n"
                                      "        n = 0\n"
                                      "    }\n"
                                      "    fn get() -> u8 => n\n"
                                      "}\n");
    using nex::analysis::flow::GraphKind;
    ASSERT_EQ(made.graphs.graphs.size(), 3U);
    EXPECT_EQ(made.graphs.graphs[0].kind, GraphKind::field_default);
    EXPECT_EQ(made.graphs.graphs[1].kind, GraphKind::drop_block);
    EXPECT_EQ(made.graphs.graphs[2].kind, GraphKind::function);
    EXPECT_EQ(printed(made, "Guard"), "drop main.Guard\n"
                                      "  param edit self: Guard\n"
                                      "b0:\n"
                                      "  %1: u8 = copy self.n\n"
                                      "  %2: u8 = const 0\n"
                                      "  %3: bool = eq %1, %2\n"
                                      "  branch %3 -> b1 [%1 == %2], b2 [%1 != %2]\n"
                                      "b1:\n"
                                      "  jump c1\n"
                                      "b2:\n"
                                      "  %4: u8 = const 0\n"
                                      "  store self.n = %4\n"
                                      "  jump c1\n"
                                      "c1:\n"
                                      "  return\n");
}

// A call through a constraint names the signature of the interface, and its modes and its result
// are those that the signature says.
TEST(FlowLower, ACallThroughAConstraintNamesTheSignature) {
    const Lowered made = lowered_main("interface Frob {\n"
                                      "    fn frob(n: u8) -> u8\n"
                                      "}\n"
                                      "fn poke<T: Frob>(x: T, n: u8) {\n"
                                      "    _ = x.frob(n)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "poke"), "fn main.poke\n"
                                     "  param x: T\n"
                                     "  param n: u8\n"
                                     "b0:\n"
                                     "  %1: T = borrow read x\n"
                                     "  %2: u8 = copy n\n"
                                     "  %3: u8 = call main.Frob.frob(%1, %2)\n"
                                     "  jump c1\n"
                                     "c1:\n"
                                     "  return\n");
}

TEST(FlowLower, AConstraintCallUsesEditAndTakeModes) {
    const Lowered made = lowered_main("interface Sink {\n"
                                      "    edit fn put(take b: Vec<u8>)\n"
                                      "}\n"
                                      "fn fill<T: Sink>(edit x: T, take b: Vec<u8>) {\n"
                                      "    x.put(take b)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "fill"), "fn main.fill\n"
                                     "  param edit x: T\n"
                                     "  param take b: Vec<u8>\n"
                                     "b0:\n"
                                     "  begin b\n"
                                     "  %1: T = borrow edit x\n"
                                     "  begin %2\n"
                                     "  %2: Vec<u8> = move b\n"
                                     "  call main.Sink.put(%1, take %2)\n"
                                     "  end-scope %2\n"
                                     "  jump c2\n"
                                     "c1:\n"
                                     "  return\n"
                                     "c2:\n"
                                     "  end-scope b\n"
                                     "  jump c1\n");
}

TEST(FlowLower, AStaticConstraintCallHasNoReceiver) {
    const Lowered made = lowered_main("interface Make {\n"
                                      "    static fn make(n: u8) -> u8\n"
                                      "}\n"
                                      "fn build<T: Make>(n: u8) {\n"
                                      "    _ = T.make(n)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "build"), "fn main.build\n"
                                      "  param n: u8\n"
                                      "b0:\n"
                                      "  %1: u8 = copy n\n"
                                      "  %2: u8 = call main.Make.make(%1)\n"
                                      "  jump c1\n"
                                      "c1:\n"
                                      "  return\n");
}

// The nodes of add: the body block, let, a + 1, a, 1, the statement of the call, the call, b, the
// return and c. The callee names the call's target and is not lowered.
TEST(FlowLower, WorkAndUses) {
    const Lowered made = lowered_main(std::string{kAdd});
    EXPECT_EQ(printed(made, "add", {.spans = false, .work = true}),
              std::string{kAddGraph} + "work: nodes 10, blocks 4, instructions 14, temporaries 5\n"
                                       "uses: fn main.consume\n");

    // Each use once, in the order that the instructions make it. Nodes: the block, two statements,
    // two calls and their two arguments.
    const Lowered twice = lowered_main("const LIMIT: u8 = 3\n"
                                       "fn g(n: u8) {}\n"
                                       "fn f() {\n"
                                       "    g(LIMIT)\n"
                                       "    g(LIMIT)\n"
                                       "}\n");
    EXPECT_EQ(printed(twice, "f", {.spans = false, .work = true}),
              "fn main.f\n"
              "b0:\n"
              "  %1: u8 = const main.LIMIT\n"
              "  call main.g(%1)\n"
              "  %2: u8 = const main.LIMIT\n"
              "  call main.g(%2)\n"
              "  jump c1\n"
              "c1:\n"
              "  return\n"
              "work: nodes 7, blocks 2, instructions 4, temporaries 2\n"
              "uses: const main.LIMIT, fn main.g\n");
}

TEST(FlowLower, TraceOfStraightLineCode) {
    const Lowered made = lowered_main(std::string{kAdd});
    EXPECT_EQ(trace(made, "add", {}),
              (std::vector<std::string>{"write c", "consume %3", "call main.consume", "consume %4",
                                        "end %4", "write $ret", "consume %5", "end c", "end b"}));
}

TEST(FlowLower, SpansPointAtTheSource) {
    const Lowered made = lowered_main("fn f(n: u8) -> u8 {\n"
                                      "    let m = n\n"
                                      "    return m\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f", {.spans = true, .work = false}), "fn main.f @1:1\n"
                                                                  "  param n: u8 @1:6\n"
                                                                  "  local $ret: u8 @1:4\n"
                                                                  "  local m: u8 @2:9\n"
                                                                  "b0:\n"
                                                                  "  begin m @2:9\n"
                                                                  "  %1: u8 = copy n @2:13\n"
                                                                  "  init m = %1 @2:5\n"
                                                                  "  %2: u8 = copy m @3:12\n"
                                                                  "  init $ret = %2 @3:5\n"
                                                                  "  jump c2 @3:5\n"
                                                                  "c1:\n"
                                                                  "  return @3:5\n"
                                                                  "c2:\n"
                                                                  "  end-scope m @3:5\n"
                                                                  "  jump c1 @3:5\n");
}

// A literal is printed as it is written, and an instruction is one line: a line break in the
// source, with the blanks around it, is one space. A string literal holds none.
TEST(FlowLower, SourceTextIsPrintedOnOneLine) {
    const Lowered made = lowered_main("fn g() -> i8 {\n"
                                      "    return -(\r\n"
                                      "        1)\n"
                                      "}\n"
                                      "fn h() { print(\"two  spaces\") }\n");
    EXPECT_EQ(printed(made, "g"), "fn main.g\n"
                                  "  local $ret: i8\n"
                                  "b0:\n"
                                  "  %1: i8 = const -( 1)\n"
                                  "  init $ret = %1\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
    const std::string literal = printed(made, "h");
    EXPECT_NE(literal.find("  %1: str = const \"two  spaces\"\n"), std::string::npos) << literal;
}

TEST(FlowLower, LiteralsAndOperators) {
    const Lowered made = lowered_main("fn f(a: i8, b: bool) -> bool {\n"
                                      "    let x: i8 = -128\n"
                                      "    let y = -a\n"
                                      "    let z = !b\n"
                                      "    let s = \"hi\"\n"
                                      "    var t = true\n"
                                      "    return a * 2 == y\n"
                                      "}\n");
    // The negated literal is one constant: 128 alone is no value of i8.
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param a: i8\n"
                                  "  param b: bool\n"
                                  "  local $ret: bool\n"
                                  "  local x: i8\n"
                                  "  local y: i8\n"
                                  "  local z: bool\n"
                                  "  local s: str\n"
                                  "  local t: bool\n"
                                  "b0:\n"
                                  "  begin x\n"
                                  "  %1: i8 = const -128\n"
                                  "  init x = %1\n"
                                  "  begin y\n"
                                  "  %2: i8 = copy a\n"
                                  "  %3: i8 = neg %2\n"
                                  "  init y = %3\n"
                                  "  begin z\n"
                                  "  %4: bool = copy b\n"
                                  "  %5: bool = not %4\n"
                                  "  init z = %5\n"
                                  "  begin s\n"
                                  "  %6: str = const \"hi\"\n"
                                  "  init s = %6\n"
                                  "  begin t\n"
                                  "  %7: bool = const true\n"
                                  "  init t = %7\n"
                                  "  %8: i8 = copy a\n"
                                  "  %9: i8 = const 2\n"
                                  "  %10: i8 = mul %8, %9\n"
                                  "  %11: i8 = copy y\n"
                                  "  %12: bool = eq %10, %11\n"
                                  "  init $ret = %12\n"
                                  "  jump c6\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope x\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope y\n"
                                  "  jump c2\n"
                                  "c4:\n"
                                  "  end-scope z\n"
                                  "  jump c3\n"
                                  "c5:\n"
                                  "  end-scope s\n"
                                  "  jump c4\n"
                                  "c6:\n"
                                  "  end-scope t\n"
                                  "  jump c5\n");
}

TEST(FlowLower, ConversionsAndLengths) {
    const Lowered made = lowered_main("struct Pair {\n"
                                      "    bytes: [u8; 2]\n"
                                      "}\n"
                                      "fn make() -> Vec<u8> => make()\n"
                                      "fn f(n: u8, s: str, p: Pair, take b: Vec<u8>) {\n"
                                      "    let wide = u32(n)\n"
                                      "    let a = b.len\n"
                                      "    let c = s.len\n"
                                      "    let d = p.bytes.len\n"
                                      "    let e = make().len\n"
                                      "    let g = \"ab\".len\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param n: u8\n"
                                  "  param s: str\n"
                                  "  param p: Pair\n"
                                  "  param take b: Vec<u8>\n"
                                  "  local wide: u32\n"
                                  "  local a: usize\n"
                                  "  local c: usize\n"
                                  "  local d: usize\n"
                                  "  local e: usize\n"
                                  "  local g: usize\n"
                                  "b0:\n"
                                  "  begin b\n"
                                  "  begin wide\n"
                                  "  %1: u8 = copy n\n"
                                  "  %2: u32 = convert %1\n"
                                  "  init wide = %2\n"
                                  "  begin a\n"
                                  "  %3: Vec<u8> = borrow read b\n"
                                  "  %4: usize = len %3\n"
                                  "  init a = %4\n"
                                  "  begin c\n"
                                  "  %5: str = borrow read s\n"
                                  "  %6: usize = len %5\n"
                                  "  init c = %6\n"
                                  "  begin d\n"
                                  "  %7: [u8; 2] = borrow read p.bytes\n"
                                  "  %8: usize = len %7\n"
                                  "  init d = %8\n"
                                  "  begin e\n"
                                  "  begin %9\n"
                                  "  %9: Vec<u8> = call main.make()\n"
                                  "  %10: Vec<u8> = borrow read %9\n"
                                  "  %11: usize = len %10\n"
                                  "  init e = %11\n"
                                  "  end-scope %9\n"
                                  "  begin g\n"
                                  "  %12: str = const \"ab\"\n"
                                  "  %13: usize = len %12\n"
                                  "  init g = %13\n"
                                  "  jump c8\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope b\n"
                                  "  jump c1\n"
                                  "c3:\n"
                                  "  end-scope wide\n"
                                  "  jump c2\n"
                                  "c4:\n"
                                  "  end-scope a\n"
                                  "  jump c3\n"
                                  "c5:\n"
                                  "  end-scope c\n"
                                  "  jump c4\n"
                                  "c6:\n"
                                  "  end-scope d\n"
                                  "  jump c5\n"
                                  "c7:\n"
                                  "  end-scope e\n"
                                  "  jump c6\n"
                                  "c8:\n"
                                  "  end-scope g\n"
                                  "  jump c7\n");
}

// A local const is a name for its value, and it and a comptime assert run nothing.
TEST(FlowLower, ConstantsAreReadWhereTheyAreNamed) {
    const Lowered made = lowered_main("const LIMIT: u8 = 3\n"
                                      "const TABLE: [u8; 2] = [1, 2]\n"
                                      "fn peek(t: [u8; 2]) {}\n"
                                      "fn f() {\n"
                                      "    const HERE: u8 = 4\n"
                                      "    comptime assert(HERE == 4)\n"
                                      "    let a = LIMIT\n"
                                      "    let b = HERE\n"
                                      "    peek(TABLE)\n"
                                      "    let c = TABLE.len\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f", {.spans = false, .work = true}),
              "fn main.f\n"
              "  local a: u8\n"
              "  local b: u8\n"
              "  local c: usize\n"
              "b0:\n"
              "  begin a\n"
              "  %1: u8 = const main.LIMIT\n"
              "  init a = %1\n"
              "  begin b\n"
              "  %2: u8 = const HERE\n"
              "  init b = %2\n"
              "  begin %3\n"
              "  %3: [u8; 2] = const main.TABLE\n"
              "  %4: [u8; 2] = borrow read %3\n"
              "  call main.peek(%4)\n"
              "  end-scope %3\n"
              "  begin c\n"
              "  begin %5\n"
              "  %5: [u8; 2] = const main.TABLE\n"
              "  %6: [u8; 2] = borrow read %5\n"
              "  %7: usize = len %6\n"
              "  init c = %7\n"
              "  end-scope %5\n"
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
              "  jump c3\n"
              // The block, six statements and, of them, a, b, TABLE, the call and TABLE.len.
              "work: nodes 12, blocks 5, instructions 21, temporaries 7\n"
              "uses: const main.LIMIT, const main.TABLE, fn main.peek\n");
}

TEST(FlowLower, DiscardsAndParentheses) {
    const Lowered made = lowered_main("struct Pair {\n"
                                      "    n: u8\n"
                                      "}\n"
                                      "fn make() -> Vec<u8> => make()\n"
                                      "fn f(take a: Vec<u8>, take b: Vec<u8>, p: Pair) {\n"
                                      "    _ = a\n"
                                      "    _ = make()\n"
                                      "    _ = p.n\n"
                                      "    let c = (b)\n"
                                      "    let d = ((p.n))\n"
                                      "    let e = ((c))\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param take a: Vec<u8>\n"
                                  "  param take b: Vec<u8>\n"
                                  "  param p: Pair\n"
                                  "  local c: Vec<u8>\n"
                                  "  local d: u8\n"
                                  "  local e: Vec<u8>\n"
                                  "b0:\n"
                                  "  begin a\n"
                                  "  begin b\n"
                                  "  begin %1\n"
                                  "  %1: Vec<u8> = move a\n"
                                  "  end-scope %1\n"
                                  "  begin %2\n"
                                  "  %2: Vec<u8> = call main.make()\n"
                                  "  end-scope %2\n"
                                  "  %3: u8 = copy p.n\n"
                                  "  begin c\n"
                                  "  begin %4\n"
                                  "  %4: Vec<u8> = move b\n"
                                  "  init c = %4\n"
                                  "  end-scope %4\n"
                                  "  begin d\n"
                                  "  %5: u8 = copy p.n\n"
                                  "  init d = %5\n"
                                  "  begin e\n"
                                  "  begin %6\n"
                                  "  %6: Vec<u8> = move c\n"
                                  "  init e = %6\n"
                                  "  end-scope %6\n"
                                  "  jump c6\n"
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
                                  "  jump c4\n"
                                  "c6:\n"
                                  "  end-scope e\n"
                                  "  jump c5\n");
}

using Lines = std::vector<std::string>;

// The first block of a graph of module "main", as lines.
[[nodiscard]] Lines first_block(const Lowered& made, std::string_view name) {
    return block_lines(printed(made, name)).at("b0");
}

// The reference: a parenthesized expression passes its position through, and forming a view, an
// index, a range and a member read are uses that do not move a binding. So parentheses around an
// owner change none of them: the owner is viewed, indexed or read where it is, and no temporary
// takes its place.
TEST(FlowLower, ParenthesesAroundAnOwnerConvertedToAViewDoNotMoveIt) {
    const Lowered made = lowered_main("fn see(v: View<u8>) {}\n"
                                      "fn fill(edit w: ViewMut<u8>) {}\n"
                                      "fn returned(take x: Vec<u8>) -> View<u8> {\n"
                                      "    return (x)\n"
                                      "}\n"
                                      "fn passed(x: Vec<u8>) { see((x)) }\n"
                                      "fn filled(edit x: Vec<u8>) { fill((x)) }\n"
                                      "fn bound(x: Vec<u8>) {\n"
                                      "    let v: View<u8> = (x)\n"
                                      "}\n"
                                      "fn nested(x: Vec<u8>) {\n"
                                      "    let v: View<u8> = ((x))\n"
                                      "}\n");
    EXPECT_EQ(first_block(made, "returned"),
              (Lines{"begin x", "%1: View<u8> = view read x", "init $ret = %1", "jump c2"}));
    EXPECT_EQ(first_block(made, "passed"),
              (Lines{"%1: View<u8> = view read x", "call main.see(%1)", "jump c1"}));
    EXPECT_EQ(first_block(made, "filled"),
              (Lines{"%1: ViewMut<u8> = view edit x", "call main.fill(%1)", "jump c1"}));
    const Lines bound{"begin v", "%1: View<u8> = view read x", "init v = %1", "jump c2"};
    EXPECT_EQ(first_block(made, "bound"), bound);
    EXPECT_EQ(first_block(made, "nested"), bound);
}

TEST(FlowLower, ParenthesesAroundAnOwnerThatIsIndexedOrReadDoNotMoveIt) {
    const Lowered made = lowered_main("struct S {\n"
                                      "    a: u8\n"
                                      "}\n"
                                      "fn ranged(x: Vec<u8>) {\n"
                                      "    let v: View<u8> = (x)[1..]\n"
                                      "}\n"
                                      "fn length(x: Vec<u8>) -> usize => (x).len\n"
                                      "fn element(x: Vec<u8>) -> u8 => (x)[0]\n"
                                      "fn set(edit s: S) { (s).a = 1 }\n"
                                      "fn set_element(edit x: Vec<u8>) { (x)[0] = 1 }\n");
    EXPECT_EQ(first_block(made, "ranged"),
              (Lines{"begin v", "%1: Vec<u8> = borrow read x", "%2: usize = const 1",
                     "%3: usize = len %1", "check-range %2, %3, %3",
                     "%4: View<u8> = subview %1[%2..%3]", "init v = %4", "jump c2"}));
    EXPECT_EQ(
        first_block(made, "length"),
        (Lines{"%1: Vec<u8> = borrow read x", "%2: usize = len %1", "init $ret = %2", "jump c1"}));
    EXPECT_EQ(first_block(made, "element"),
              (Lines{"%1: Vec<u8> = borrow read x", "%2: usize = const 0", "%3: usize = len %1",
                     "check-index %2, %3", "%4: u8 = copy %1[%2]", "init $ret = %4", "jump c1"}));
    EXPECT_EQ(first_block(made, "set"), (Lines{"%1: u8 = const 1", "store s.a = %1", "jump c1"}));
    EXPECT_EQ(first_block(made, "set_element"),
              (Lines{"%1: Vec<u8> = borrow edit x", "%2: usize = const 0", "%3: usize = len %1",
                     "check-index %2, %3", "%4: u8 = const 1", "store %1[%2] = %4", "jump c1"}));
}

// What each form puts an operand into, and the operand. {} stands where the operand is written.
struct Form {
    std::string_view name;
    std::string_view function;  // a function f, with {} in the place that the parentheses go around
    std::string_view operand;
};

constexpr std::string_view kDeclarations{"enum E { bad }\n"
                                         "enum Shape { flat(u8), deep(Vec<u8>) }\n"
                                         "struct S {\n"
                                         "    a: u8\n"
                                         "    fn get() -> u8 => a\n"
                                         "    edit fn bump() {}\n"
                                         "    take fn eat() {}\n"
                                         "}\n"
                                         "fn peek(b: Vec<u8>) {}\n"
                                         "fn grow(edit b: Vec<u8>) {}\n"
                                         "fn eat(take b: Vec<u8>) {}\n"
                                         "fn see(v: View<u8>) {}\n"
                                         "fn fill(edit w: ViewMut<u8>) {}\n"
                                         "fn show(n: u8) {}\n"
                                         "fn keep(take s: Shape) {}\n"
                                         "fn one() {}\n"
                                         "struct H {\n"
                                         "    buf: Vec<u8>\n"
                                         "    r: Result<u8, E>\n"
                                         "}\n"
                                         "fn mkh() -> H => mkh()\n"};

// The owner's ruling: parentheses are transparent to ownership, access modes and place identity, so
// a graph is the same with the operand in parentheses, or in two pairs, as without them.
constexpr std::array kForms{
    Form{.name = "field converted to a view",
         .function = "fn f(h: H) { see({}) }",
         .operand = "h.buf"},
    Form{.name = "field of a call converted to a view",
         .function = "fn f() { see({}) }",
         .operand = "mkh().buf"},
    Form{.name = "range converted to a ViewMut",
         .function = "fn f(edit x: Vec<u8>) { fill({}) }",
         .operand = "x[1..]"},
    Form{.name = "scrutinee that is a field",
         .function = "fn f(h: H) { match {} { .ok(_) => one(), .err(_) => one() } }",
         .operand = "h.r"},
    Form{.name = "question mark on a field",
         .function = "fn f(h: H) throws(E) { let y = {}? }",
         .operand = "h.r"},
    Form{.name = "discard of a field", .function = "fn f(h: H) { _ = {} }", .operand = "h.r"},
    Form{.name = "read argument", .function = "fn f(take x: Vec<u8>) { peek({}) }", .operand = "x"},
    Form{.name = "edit argument", .function = "fn f(edit x: Vec<u8>) { grow({}) }", .operand = "x"},
    Form{.name = "read receiver", .function = "fn f(s: S) -> u8 => {}.get()", .operand = "s"},
    Form{.name = "edit receiver", .function = "fn f(edit s: S) { {}.bump() }", .operand = "s"},
    Form{.name = "take receiver", .function = "fn f(take s: S) { {}.eat() }", .operand = "s"},
    Form{.name = "built-in receiver",
         .function = "fn f(edit x: Vec<u8>) { {}.clear() }",
         .operand = "x"},
    Form{.name = "scrutinee",
         .function = "fn f(take o: Option<Vec<u8>>) { match {} { .some(_) => one(), .none => "
                     "one() } }",
         .operand = "o"},
    Form{.name = "scrutinee bound whole",
         .function =
             "fn f(take s: Shape) { match {} { .flat(n) => show(n), other => keep(take other) } }",
         .operand = "s"},
    Form{.name = "field", .function = "fn f(s: S) -> u8 => {}.a", .operand = "s"},
    Form{.name = "length", .function = "fn f(x: Vec<u8>) -> usize => {}.len", .operand = "x"},
    Form{.name = "index", .function = "fn f(x: Vec<u8>) -> u8 => {}[0]", .operand = "x"},
    Form{.name = "range",
         .function = "fn f(x: Vec<u8>) { let v: View<u8> = {}[1..] }",
         .operand = "x"},
    Form{
        .name = "indexed write", .function = "fn f(edit x: Vec<u8>) { {}[0] = 1 }", .operand = "x"},
    Form{.name = "field write", .function = "fn f(edit s: S) { {}.a = 1 }", .operand = "s"},
    Form{.name = "view binding",
         .function = "fn f(x: Vec<u8>) { let v: View<u8> = {} }",
         .operand = "x"},
    Form{.name = "view result",
         .function = "fn f(take x: Vec<u8>) -> View<u8> { return {} }",
         .operand = "x"},
    Form{.name = "view argument", .function = "fn f(x: Vec<u8>) { see({}) }", .operand = "x"},
    Form{.name = "static view", .function = "fn f() { see({}) }", .operand = "[1, 2]"},
    Form{.name = "ViewMut reborrow",
         .function = "fn f(edit w: ViewMut<u8>) { fill({}) }",
         .operand = "w"},
    Form{.name = "ViewMut of an owner",
         .function = "fn f(edit x: Vec<u8>) { fill({}) }",
         .operand = "x"},
    Form{.name = "binding", .function = "fn f(take x: Vec<u8>) { let c = {} }", .operand = "x"},
    Form{.name = "result",
         .function = "fn f(take x: Vec<u8>) -> Vec<u8> { return {} }",
         .operand = "x"},
    Form{.name = "discard", .function = "fn f(take x: Vec<u8>) { _ = {} }", .operand = "x"},
    Form{.name = "assignment",
         .function = "fn f(take x: Vec<u8>, edit y: Vec<u8>) { y = {} }",
         .operand = "x"},
    Form{.name = "array element",
         .function = "fn f(take x: Vec<u8>) { let a = [{}] }",
         .operand = "x"},
    Form{.name = "operator", .function = "fn f(n: u8, m: u8) -> bool => {} < m", .operand = "n"},
    Form{.name = "condition", .function = "fn f(b: bool) { if {} { one() } }", .operand = "b"},
    Form{.name = "arm value",
         .function = "fn f(o: Option<u8>, take a: Vec<u8>, take b: Vec<u8>) { let y = match o { "
                     ".some(_) => {}, .none => b } }",
         .operand = "a"},
    Form{.name = "catch operand",
         .function = "fn f(take r: Result<Vec<u8>, E>, take b: Vec<u8>) { let y = {} catch b }",
         .operand = "r"},
    Form{.name = "catch fallback",
         .function = "fn f(take r: Result<Vec<u8>, E>, take b: Vec<u8>) { let y = r catch {} }",
         .operand = "b"},
    Form{.name = "question mark",
         .function = "fn f(take r: Result<Vec<u8>, E>) throws(E) { let y = {}? }",
         .operand = "r"},
};

// The text of the form with the operand as written.
[[nodiscard]] std::string with_operand(const Form& form, std::string_view operand) {
    std::string text{form.function};
    text.replace(text.find("{}"), 2, operand);
    return text;
}

[[nodiscard]] std::string printed_with(const Form& form, std::string_view operand) {
    const Lowered made = lowered_main(std::string{kDeclarations} + with_operand(form, operand));
    return printed(made, "f");
}

TEST(FlowLower, ParenthesesLowerAsWhatTheyHold) {
    for (const Form& form : kForms) {
        SCOPED_TRACE(form.name);
        const std::string plain = printed_with(form, form.operand);
        EXPECT_FALSE(plain.empty());
        EXPECT_EQ(printed_with(form, std::format("({})", form.operand)), plain);
        EXPECT_EQ(printed_with(form, std::format("(({}))", form.operand)), plain);
    }
}

// A `take` argument is not among the forms: the marker stands before a name or `self` only, so a
// parenthesized binding cannot be written there (ADR 0058, rule 1).
TEST(FlowLower, AParenthesizedBindingAtATakeArgumentIsMissingItsMarker) {
    for (const std::string_view operand : {"(x)", "((x))"}) {
        const auto made = analysis_fixture::type_check(
            {{.path = "main",
              .text = std::format("fn eat(take b: Vec<u8>) {{}}\n"
                                  "fn f(take x: Vec<u8>) {{ eat({}) }}\n",
                                  operand)}});
        EXPECT_EQ(names_fixture::reported_of(made.checked, made.analysis.diagnostics),
                  (std::vector<names_fixture::Reported>{{"NX0212", "main", 2}}))
            << operand;
    }
}

// The same, as goldens from the rule: a parenthesized binding at a read or edit argument is
// borrowed, in the receiver of an edit method it is borrowed to edit, and a ViewMut that is passed
// on is reborrowed. Nothing is moved but where the unparenthesized binding is, as in `takes`.
TEST(FlowLower, AParenthesizedBindingIsBorrowedWhereItsSiteBorrows) {
    const Lowered made = lowered_main(std::string{kDeclarations} +
                                      "fn reads(take x: Vec<u8>) { peek((x)) }\n"
                                      "fn edits(edit x: Vec<u8>) { grow(((x))) }\n"
                                      "fn clears(edit x: Vec<u8>) { (x).clear() }\n"
                                      "fn reborrows(edit w: ViewMut<u8>) { fill((w)) }\n"
                                      "fn takes(take x: Vec<u8>) { eat(take x) }\n");
    EXPECT_EQ(first_block(made, "reads"),
              (Lines{"begin x", "%1: Vec<u8> = borrow read x", "call main.peek(%1)", "jump c2"}));
    EXPECT_EQ(first_block(made, "edits"),
              (Lines{"%1: Vec<u8> = borrow edit x", "call main.grow(%1)", "jump c1"}));
    EXPECT_EQ(first_block(made, "clears"),
              (Lines{"%1: Vec<u8> = borrow edit x", "call Vec.clear(%1)", "jump c1"}));
    EXPECT_EQ(first_block(made, "reborrows"),
              (Lines{"%1: ViewMut<u8> = borrow edit w", "call main.fill(%1)", "jump c1"}));
    EXPECT_EQ(first_block(made, "takes"),
              (Lines{"begin x", "begin %1", "%1: Vec<u8> = move x", "call main.eat(take %1)",
                     "end-scope %1", "jump c2"}));
}

// The parentheses make no instruction, so the spans are those of what they hold.
TEST(FlowLower, ParenthesesAddNoSpanOfTheirOwn) {
    const Lowered made = lowered_main("fn peek(b: Vec<u8>) {}\n"
                                      "fn f(b: Vec<u8>) {\n"
                                      "    peek((b))\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f", {.spans = true, .work = false}),
              "fn main.f @2:1\n"
              "  param b: Vec<u8> @2:6\n"
              "b0:\n"
              "  %1: Vec<u8> = borrow read b @3:11\n"
              "  call main.peek(%1) @3:5\n"
              "  jump c1 @4:1\n"
              "c1:\n"
              "  return @4:1\n");
}

// The line of a printed graph that holds the text, or an empty string.
[[nodiscard]] std::string line_with(const std::string& text, std::string_view needle) {
    const std::size_t at = text.find(needle);
    if (at == std::string::npos) {
        return {};
    }
    const std::size_t before = text.rfind('\n', at);
    const std::size_t begin = before == std::string::npos ? 0 : before + 1;
    return text.substr(begin, text.find('\n', at) - begin);
}

// A read and an array that is viewed come from the expression
// inside the parentheses, so their spans start at what the parentheses hold. The `?` and the
// `match` are the parenthesized expression's own results only where it is their operand, so they
// keep the span of the whole expression, which starts at the parenthesis.
TEST(FlowLower, TheSpansOfWhatParenthesesHoldAreTheirOwn) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "struct H {\n"
                                      "    r: Result<u8, E>\n"
                                      "}\n"
                                      "fn see(v: View<u8>) {}\n"
                                      "fn one() {}\n"
                                      "fn tried(h: H) throws(E) {\n"
                                      "    let y = (h.r)?\n"
                                      "}\n"
                                      "fn matched(h: H) {\n"
                                      "    match (h.r) { .ok(_) => one(), .err(_) => one() }\n"
                                      "}\n"
                                      "fn dropped(h: H) {\n"
                                      "    _ = (h.r)\n"
                                      "}\n"
                                      "fn viewed() {\n"
                                      "    see(([1, 2]))\n"
                                      "}\n");
    const nex::analysis::flow::PrintOptions spans{.spans = true, .work = false};
    EXPECT_TRUE(line_with(printed(made, "tried", spans), "copy h.r").ends_with("copy h.r @8:14"));
    EXPECT_TRUE(
        line_with(printed(made, "matched", spans), "copy h.r").ends_with("copy h.r @11:12"));
    EXPECT_TRUE(
        line_with(printed(made, "dropped", spans), "copy h.r").ends_with("copy h.r @14:10"));
    EXPECT_TRUE(line_with(printed(made, "viewed", spans), "static").ends_with("static [2] @17:10"));
    // The `?` is the whole expression, which starts at the parenthesis.
    EXPECT_TRUE(line_with(printed(made, "tried", spans), "case %1 .ok").ends_with("@8:13"));
}

TEST(FlowLower, AViewIsFormedWhereTheTypeAsksForOne) {
    const Lowered made = lowered_main("fn see(v: View<u8>) {}\n"
                                      "fn fill(edit w: ViewMut<u8>) {}\n"
                                      "fn make() -> Vec<u8> => make()\n"
                                      "fn f(edit b: Vec<u8>) {\n"
                                      "    see(b)\n"
                                      "    fill(b)\n"
                                      "    see(make())\n"
                                      "    let v: View<u8> = b\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param edit b: Vec<u8>\n"
                                  "  local v: View<u8>\n"
                                  "b0:\n"
                                  "  %1: View<u8> = view read b\n"
                                  "  call main.see(%1)\n"
                                  "  %2: ViewMut<u8> = view edit b\n"
                                  "  call main.fill(%2)\n"
                                  "  begin %3\n"
                                  "  %3: Vec<u8> = call main.make()\n"
                                  "  %4: View<u8> = view read %3\n"
                                  "  call main.see(%4)\n"
                                  "  end-scope %3\n"
                                  "  begin v\n"
                                  "  %5: View<u8> = view read b\n"
                                  "  init v = %5\n"
                                  "  jump c2\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope v\n"
                                  "  jump c1\n");
}

// throws(E) is Result<T, E>: a returned value is wrapped, and a void success is written where the
// body returns or ends.
TEST(FlowLower, ThrowingFunctionsWrapWhatTheyReturn) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "fn value(n: u8) -> u8 throws(E) { return n }\n"
                                      "fn bare() throws(E) { return }\n"
                                      "fn falls() throws(E) {}\n"
                                      "fn kept(r: Result<u8, E>) -> Result<u8, E> { return r }\n");
    EXPECT_EQ(printed(made, "value"), "fn main.value\n"
                                      "  param n: u8\n"
                                      "  local $ret: Result<u8, E>\n"
                                      "b0:\n"
                                      "  %1: u8 = copy n\n"
                                      "  init $ret = .ok(%1)\n"
                                      "  jump c1\n"
                                      "c1:\n"
                                      "  return\n");
    constexpr std::string_view kSuccess{"  local $ret: Result<void, E>\n"
                                        "b0:\n"
                                        "  init $ret = .ok\n"
                                        "  jump c1\n"
                                        "c1:\n"
                                        "  return\n"};
    EXPECT_EQ(printed(made, "bare"), "fn main.bare\n" + std::string{kSuccess});
    EXPECT_EQ(printed(made, "falls"), "fn main.falls\n" + std::string{kSuccess});
    EXPECT_EQ(printed(made, "kept"), "fn main.kept\n"
                                     "  param r: Result<u8, E>\n"
                                     "  local $ret: Result<u8, E>\n"
                                     "b0:\n"
                                     "  %1: Result<u8, E> = copy r\n"
                                     "  init $ret = %1\n"
                                     "  jump c1\n"
                                     "c1:\n"
                                     "  return\n");
}

// A void call gives no value, so there is no operand for it and nothing to write.
TEST(FlowLower, VoidValuesAreNoOperands) {
    const Lowered made = lowered_main("fn id<T>(take x: T) {}\n"
                                      "fn nothing() {}\n"
                                      "fn f() {\n"
                                      "    id(nothing())\n"
                                      "    let x = nothing()\n"
                                      "    _ = nothing()\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  local x: void\n"
                                  "b0:\n"
                                  "  call main.nothing()\n"
                                  "  call main.id()\n"
                                  "  begin x\n"
                                  "  call main.nothing()\n"
                                  "  call main.nothing()\n"
                                  "  jump c2\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope x\n"
                                  "  jump c1\n");
}

// The built-in functions read their argument, and the receiver of expect is no operand.
TEST(FlowLower, BuiltInCalls) {
    const Lowered made = lowered_main("fn f(n: u8, s: str) {\n"
                                      "    print(n)\n"
                                      "    print(s)\n"
                                      "    assert(n == 0)\n"
                                      "}\n"
                                      "test \"expects\" {\n"
                                      "    expect.equal(1, 2)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param n: u8\n"
                                  "  param s: str\n"
                                  "b0:\n"
                                  "  %1: u8 = copy n\n"
                                  "  call print(%1)\n"
                                  "  %2: str = borrow read s\n"
                                  "  call print(%2)\n"
                                  "  %3: u8 = copy n\n"
                                  "  %4: u8 = const 0\n"
                                  "  %5: bool = eq %3, %4\n"
                                  "  call assert(%5)\n"
                                  "  jump c1\n"
                                  "c1:\n"
                                  "  return\n");
    const std::string expects = printed(made, "\"expects\"");
    EXPECT_NE(expects.find("\n  call expect.equal(%1, %2)\n"), std::string::npos) << expects;
}

// A built-in method takes its receiver, which comes first, and its arguments as the built-in table
// says. Every array has one built-in type.
TEST(FlowLower, BuiltInMembersTakeTheirReceiverFirst) {
    const Lowered made = lowered_main("fn f(a: [u8; 2], v: View<u8>, edit b: Vec<Vec<u8>>,\n"
                                      "     take item: Vec<u8>) {\n"
                                      "    _ = a.get(0)\n"
                                      "    _ = v.get(0)\n"
                                      "    _ = b.push(take item)\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "f"), "fn main.f\n"
                                  "  param a: [u8; 2]\n"
                                  "  param v: View<u8>\n"
                                  "  param edit b: Vec<Vec<u8>>\n"
                                  "  param take item: Vec<u8>\n"
                                  "b0:\n"
                                  "  begin item\n"
                                  "  %1: [u8; 2] = borrow read a\n"
                                  "  %2: usize = const 0\n"
                                  "  %3: Option<u8> = call [T; n].get(%1, %2)\n"
                                  "  %4: View<u8> = borrow read v\n"
                                  "  %5: usize = const 0\n"
                                  "  %6: Option<u8> = call View.get(%4, %5)\n"
                                  "  %7: Vec<Vec<u8>> = borrow edit b\n"
                                  "  begin %8\n"
                                  "  %8: Vec<u8> = move item\n"
                                  "  %9: Result<void, AllocError> = call Vec.push(%7, take %8)\n"
                                  "  end-scope %8\n"
                                  "  jump c2\n"
                                  "c1:\n"
                                  "  return\n"
                                  "c2:\n"
                                  "  end-scope item\n"
                                  "  jump c1\n");
}

TEST(FlowLower, TestsAndFieldDefaultsHaveGraphs) {
    const Lowered made = lowered_main("struct S {\n"
                                      "    a: u8 = 3\n"
                                      "    b: u8\n"
                                      "}\n"
                                      "test \"two  words\" {\n"
                                      "    let x: u8 = 1\n"
                                      "}\n");
    EXPECT_EQ(printed(made, "S.a"), "default main.S.a\n"
                                    "  local $ret: u8\n"
                                    "b0:\n"
                                    "  %1: u8 = const 3\n"
                                    "  init $ret = %1\n"
                                    "  jump c1\n"
                                    "c1:\n"
                                    "  return\n");
    EXPECT_EQ(printed(made, "\"two  words\""), "test \"two  words\"\n"
                                               "  local x: u8\n"
                                               "b0:\n"
                                               "  begin x\n"
                                               "  %1: u8 = const 1\n"
                                               "  init x = %1\n"
                                               "  jump c2\n"
                                               "c1:\n"
                                               "  return\n"
                                               "c2:\n"
                                               "  end-scope x\n"
                                               "  jump c1\n");
}

TEST(FlowLower, GraphsComeInModuleThenSourceOrder) {
    const Lowered made =
        flow_fixture::lowered({{.path = "util", .text = "pub fn g() {}\npub const LIMIT: u8 = 1\n"},
                               {.path = "main",
                                .text = "import util\n"
                                        "struct S {\n"
                                        "    fn m() {}\n"
                                        "    a: u8 = util.LIMIT\n"
                                        "}\n"
                                        "test \"t\" {}\n"
                                        "@export\n"
                                        "fn f() {\n"
                                        "    util.g()\n"
                                        "}\n"}});
    std::string headings;
    for (const nex::analysis::flow::Graph& graph : made.graphs.graphs) {
        const std::string text = flow_fixture::text_of(made, graph, {.spans = true, .work = false});
        headings += text.substr(0, text.find('\n') + 1);
    }
    EXPECT_EQ(headings, "fn main.S.m @3:5\n"
                        "default main.S.a @4:5\n"
                        "test \"t\" @6:1\n"
                        "fn main.f @8:1\n"
                        "fn util.g @1:1\n");
    const std::string f = printed(made, "f", {.spans = false, .work = true});
    EXPECT_NE(f.find("\n  call util.g()\n"), std::string::npos) << f;
    EXPECT_NE(f.find("\nuses: fn util.g\n"), std::string::npos) << f;
    const std::string a = printed(made, "S.a", {.spans = false, .work = true});
    EXPECT_NE(a.find("\n  %1: u8 = const util.LIMIT\n"), std::string::npos) << a;
    EXPECT_NE(a.find("\nuses: const util.LIMIT\n"), std::string::npos) << a;
}

}  // namespace

// ADR 0055, row 28: the place with its index check, then the new value.
TEST(FlowLower, ReplaceEvaluatesTheIndexOfThePlaceBeforeTheNewValue) {
    const Lowered made = lowered_main("fn at() -> usize { return 0 }\n"
                                      "fn fresh() -> Vec<u8> { return Vec.new() }\n"
                                      "fn f(edit v: Vec<Vec<u8>>) {\n"
                                      "    _ = replace(edit v[at()], fresh())\n"
                                      "}\n");
    std::string text;
    for (const std::string& line : first_block(made, "f")) {
        text += line + "\n";
    }
    const std::size_t index = text.find("main.at()");
    const std::size_t value = text.find("main.fresh()");
    const std::size_t exchange = text.find("call replace(");
    ASSERT_NE(exchange, std::string::npos) << text;
    EXPECT_LT(index, value) << text;
    EXPECT_LT(value, exchange) << text;
    // The place is lent for change, and the new value is taken.
    EXPECT_NE(text.find("= borrow edit %1["), std::string::npos) << text;
    EXPECT_NE(text.find("call replace(%4, take %5)"), std::string::npos) << text;
}
