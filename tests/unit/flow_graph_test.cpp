// The control-flow graph on its own (slice 7 spec, The graph and Ownership of temporaries): guard
// facts, what an instruction consumes and which blocks are reached.
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "flow_fixture.hpp"
#include "frontend/syntax.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace {

using flow_fixture::Draft;
using nex::BinaryOp;
using nex::analysis::TypeKind;
using nex::analysis::TypeTable;
using nex::analysis::flow::Access;
using nex::analysis::flow::Aggregate;
using nex::analysis::flow::AggregateKind;
using nex::analysis::flow::ArgumentMode;
using nex::analysis::flow::Begin;
using nex::analysis::flow::BinaryInstr;
using nex::analysis::flow::BlockId;
using nex::analysis::flow::Branch;
using nex::analysis::flow::CallInstr;
using nex::analysis::flow::CheckIndex;
using nex::analysis::flow::CheckRange;
using nex::analysis::flow::Const;
using nex::analysis::flow::consumed;
using nex::analysis::flow::Convert;
using nex::analysis::flow::DefaultValue;
using nex::analysis::flow::Edge;
using nex::analysis::flow::EndScope;
using nex::analysis::flow::Fact;
using nex::analysis::flow::fact_of;
using nex::analysis::flow::FailTest;
using nex::analysis::flow::Graph;
using nex::analysis::flow::Init;
using nex::analysis::flow::InstructionData;
using nex::analysis::flow::Jump;
using nex::analysis::flow::Len;
using nex::analysis::flow::LocalId;
using nex::analysis::flow::LocalKind;
using nex::analysis::flow::Place;
using nex::analysis::flow::ProjectionKind;
using nex::analysis::flow::reachable;
using nex::analysis::flow::Read;
using nex::analysis::flow::Relation;
using nex::analysis::flow::ReturnTerminator;
using nex::analysis::flow::Static;
using nex::analysis::flow::Store;
using nex::analysis::flow::Subview;
using nex::analysis::flow::TempId;
using nex::analysis::flow::UnaryInstr;
using nex::analysis::flow::Unpack;
using nex::analysis::flow::Unreachable;
using nex::analysis::flow::Wrap;

// b0 makes %3 from %1 op %2 and branches on it to b1 and b2.
[[nodiscard]] Graph comparison(TypeTable& types, BinaryOp op, TypeKind left, TypeKind right) {
    Draft draft;
    const TempId lhs = draft.add_temp(types.of(left), false);
    const TempId rhs = draft.add_temp(types.of(right), false);
    const TempId condition = draft.add_temp(types.of(TypeKind::boolean), false);
    const BlockId head = draft.add_block();
    const BlockId yes = draft.add_block();
    const BlockId no = draft.add_block();
    draft.emit(head, BinaryInstr{.result = condition, .op = op, .lhs = lhs, .rhs = rhs});
    draft.end(head, Branch{.condition = condition, .on_true = yes, .on_false = no});
    return draft.take();
}

// Both operands of one kind.
[[nodiscard]] Graph comparison(TypeTable& types, BinaryOp op, TypeKind operands) {
    return comparison(types, op, operands, operands);
}

TEST(FlowGraph, FactsOfEachComparison) {
    struct Row {
        BinaryOp op;
        Relation on_true;
        Relation on_false;
    };
    using enum Relation;
    constexpr std::array<Row, 6> kRows{{
        {.op = BinaryOp::equal, .on_true = equal, .on_false = not_equal},
        {.op = BinaryOp::not_equal, .on_true = not_equal, .on_false = equal},
        {.op = BinaryOp::less, .on_true = less, .on_false = greater_equal},
        {.op = BinaryOp::less_equal, .on_true = less_equal, .on_false = greater},
        {.op = BinaryOp::greater, .on_true = greater, .on_false = less_equal},
        {.op = BinaryOp::greater_equal, .on_true = greater_equal, .on_false = less},
    }};
    using enum TypeKind;
    constexpr std::array kIntegers{
        i8, i16, i32, i64, u8, u16, u32, u64, isize, usize, untyped_integer};
    for (const TypeKind kind : kIntegers) {
        for (const Row& row : kRows) {
            SCOPED_TRACE(testing::Message() << "kind " << static_cast<int>(kind) << ", op "
                                            << static_cast<int>(row.op));
            TypeTable types;
            const Graph graph = comparison(types, row.op, kind);
            const TempId lhs{.index = 0};
            const TempId rhs{.index = 1};
            EXPECT_EQ(fact_of(graph, types, BlockId{.index = 0}, Edge::on_true),
                      (Fact{.left = lhs, .relation = row.on_true, .right = rhs}));
            EXPECT_EQ(fact_of(graph, types, BlockId{.index = 0}, Edge::on_false),
                      (Fact{.left = lhs, .relation = row.on_false, .right = rhs}));
        }
    }
}

void expect_no_facts(const Graph& graph, const TypeTable& types, BlockId block) {
    EXPECT_EQ(fact_of(graph, types, block, Edge::on_true), std::nullopt);
    EXPECT_EQ(fact_of(graph, types, block, Edge::on_false), std::nullopt);
}

TEST(FlowGraph, NoFactsForFloatsBoolsOrNonComparisons) {
    const BlockId head{.index = 0};
    {
        SCOPED_TRACE("floats");
        for (const TypeKind kind : {TypeKind::f32, TypeKind::f64}) {
            TypeTable types;
            expect_no_facts(comparison(types, BinaryOp::less, kind), types, head);
        }
    }
    {
        SCOPED_TRACE("bools");
        TypeTable types;
        expect_no_facts(comparison(types, BinaryOp::equal, TypeKind::boolean), types, head);
    }
    {
        SCOPED_TRACE("an add");
        TypeTable types;
        expect_no_facts(comparison(types, BinaryOp::add, TypeKind::u8), types, head);
    }
    {
        SCOPED_TRACE("a copy");
        TypeTable types;
        Draft draft;
        const TempId condition = draft.add_temp(types.of(TypeKind::boolean), false);
        const LocalId flag = draft.add_local(LocalKind::binding, "flag");
        const BlockId block = draft.add_block();
        const BlockId yes = draft.add_block();
        const BlockId no = draft.add_block();
        draft.emit(block, Read{.result = condition,
                               .access = Access::copy,
                               .place = {.root = flag, .projections = {}}});
        draft.end(block, Branch{.condition = condition, .on_true = yes, .on_false = no});
        expect_no_facts(draft.take(), types, block);
    }
    {
        SCOPED_TRACE("no branch");
        TypeTable types;
        Draft draft;
        const BlockId block = draft.add_block();
        draft.end(block, ReturnTerminator{});
        expect_no_facts(draft.take(), types, block);
    }
}

// A fact orders two integers. Where one operand is a type parameter or is handed_off, the order of
// the pair is not known, whichever side it stands on.
TEST(FlowGraph, NoFactUnlessBothOperandsAreIntegers) {
    const BlockId head{.index = 0};
    for (const TypeKind open : {TypeKind::handed_off, TypeKind::error, TypeKind::f64}) {
        for (const BinaryOp op : {BinaryOp::equal, BinaryOp::less, BinaryOp::greater_equal}) {
            SCOPED_TRACE(testing::Message()
                         << "open " << static_cast<int>(open) << ", op " << static_cast<int>(op));
            TypeTable left_only;
            expect_no_facts(comparison(left_only, op, TypeKind::i64, open), left_only, head);
            TypeTable right_only;
            expect_no_facts(comparison(right_only, op, open, TypeKind::i64), right_only, head);
        }
    }
}

TEST(FlowGraph, NoFactWhenTheComparisonIsInAnotherBlock) {
    TypeTable types;
    Draft draft;
    const TempId lhs = draft.add_temp(types.of(TypeKind::u8), false);
    const TempId rhs = draft.add_temp(types.of(TypeKind::u8), false);
    const TempId condition = draft.add_temp(types.of(TypeKind::boolean), false);
    const BlockId made = draft.add_block();
    const BlockId head = draft.add_block();
    const BlockId yes = draft.add_block();
    const BlockId no = draft.add_block();
    draft.emit(made,
               BinaryInstr{.result = condition, .op = BinaryOp::less, .lhs = lhs, .rhs = rhs});
    draft.end(made, Jump{.target = head});
    draft.end(head, Branch{.condition = condition, .on_true = yes, .on_false = no});
    expect_no_facts(draft.take(), types, head);
}

TEST(FlowGraph, ConsumedFollowsTheTable) {
    const auto temp = [](std::uint32_t index) { return TempId{.index = index}; };
    const LocalId local{.index = 0};
    const BlockId block{.index = 0};
    const Place bare{.root = temp(2), .projections = {}};
    const Place payload{.root = temp(2),
                        .projections = {{.kind = ProjectionKind::payload, .name = "ok"}}};
    const Place named{.root = local, .projections = {}};

    struct Row {
        std::string_view what;
        InstructionData data;
        std::vector<TempId> expected;
    };

    const std::vector<Row> rows{
        {.what = "init", .data = Init{.local = local, .value = temp(1)}, .expected = {temp(1)}},
        {.what = "init of .ok of void",
         .data = Init{.local = local, .value = std::nullopt, .wrap = Wrap::ok},
         .expected = {}},
        {.what = "init $ret = .err(%3)",
         .data = Init{.local = local, .value = temp(2), .wrap = Wrap::err},
         .expected = {temp(2)}},
        {.what = "store", .data = Store{.place = named, .value = temp(3)}, .expected = {temp(3)}},
        {.what = "aggregate with a spread",
         .data = Aggregate{.result = temp(3),
                           .kind = AggregateKind::array,
                           .parts = {{.value = temp(0), .name = {}},
                                     {.value = temp(1), .spread = true, .name = {}},
                                     {.value = temp(2), .name = {}}}},
         .expected = {temp(0), temp(2)}},
        {.what = "call with a take, a read and an open argument",
         .data = CallInstr{.result = temp(3),
                           .arguments = {{.value = temp(0), .mode = ArgumentMode::take},
                                         {.value = temp(1), .mode = ArgumentMode::read},
                                         {.value = temp(2), .mode = ArgumentMode::open}}},
         .expected = {temp(0)}},
        {.what = "unpack",
         .data = Unpack{.source = local, .parts = {{.path = {}, .binding = local}}},
         .expected = {}},
        {.what = "fail-test", .data = FailTest{.error = temp(4)}, .expected = {temp(4)}},
        {.what = "move %3",
         .data = Read{.result = temp(3), .access = Access::move, .place = bare},
         .expected = {temp(2)}},
        {.what = "transfer? %3",
         .data = Read{.result = temp(3), .access = Access::transfer_open, .place = bare},
         .expected = {temp(2)}},
        {.what = "move %3.ok",
         .data = Read{.result = temp(3), .access = Access::move, .place = payload},
         .expected = {}},
        {.what = "move of a local",
         .data = Read{.result = temp(3), .access = Access::move, .place = named},
         .expected = {}},
        {.what = "copy %3",
         .data = Read{.result = temp(3), .access = Access::copy, .place = bare},
         .expected = {}},
        {.what = "borrow read %3",
         .data = Read{.result = temp(3), .access = Access::borrow_read, .place = bare},
         .expected = {}},
        {.what = "access? %3",
         .data = Read{.result = temp(3), .access = Access::access_open, .place = bare},
         .expected = {}},
        {.what = "const", .data = Const{.result = temp(1), .value = true}, .expected = {}},
        {.what = "static", .data = Static{.result = temp(1), .elements = 2}, .expected = {}},
        {.what = "unary",
         .data = UnaryInstr{.result = temp(1), .operand = temp(0)},
         .expected = {}},
        {.what = "binary",
         .data = BinaryInstr{.result = temp(2), .lhs = temp(0), .rhs = temp(1)},
         .expected = {}},
        {.what = "convert", .data = Convert{.result = temp(1), .operand = temp(0)}, .expected = {}},
        {.what = "len", .data = Len{.result = temp(1), .base = temp(0)}, .expected = {}},
        {.what = "check-index",
         .data = CheckIndex{.index = temp(0), .length = temp(1)},
         .expected = {}},
        {.what = "check-range",
         .data = CheckRange{.lower = temp(0), .upper = temp(1), .length = temp(2)},
         .expected = {}},
        {.what = "subview",
         .data = Subview{.result = temp(3), .base = temp(0), .lower = temp(1), .upper = temp(2)},
         .expected = {}},
        {.what = "default",
         .data = DefaultValue{.result = temp(0), .field = {.index = 0}},
         .expected = {}},
        {.what = "begin", .data = Begin{.item = temp(0)}, .expected = {}},
        {.what = "end-scope", .data = EndScope{.item = temp(0)}, .expected = {}},
    };
    for (const Row& row : rows) {
        SCOPED_TRACE(row.what);
        Draft draft;
        ASSERT_EQ(draft.add_block(), block);
        draft.emit(block, row.data);
        const Graph graph = draft.take();
        EXPECT_EQ(consumed(graph.blocks.front().instructions.front()), row.expected);
    }
}

TEST(FlowGraph, AnUnpackNamesItsSourceAndBindings) {
    Draft draft;
    const BlockId block = draft.add_block();
    draft.emit(block, Unpack{.source = {.index = 2},
                             .parts = {{.path = {}, .binding = LocalId{.index = 0}},
                                       {.path = {}},
                                       {.path = {}, .binding = LocalId{.index = 1}}}});
    const Graph graph = draft.take();
    const auto mentions =
        nex::analysis::flow::detail::mentions_of(graph.blocks.front().instructions.front());
    EXPECT_EQ((std::vector<LocalId>{mentions.locals.begin(), mentions.locals.end()}),
              (std::vector<LocalId>{{.index = 2}, {.index = 0}, {.index = 1}}));
    EXPECT_EQ(mentions.read.size(), 0U);
    EXPECT_FALSE(mentions.defined.has_value());
}

TEST(FlowGraph, ReachableIgnoresBlocksWithNoPathFromTheEntry) {
    TypeTable types;
    Draft draft;
    const TempId condition = draft.add_temp(types.of(TypeKind::boolean), false);
    const LocalId local = draft.add_local(LocalKind::binding, "x");
    std::array<BlockId, 7> b{};
    for (BlockId& block : b) {
        block = draft.add_block();
    }
    draft.end(b[0], Branch{.condition = condition, .on_true = b[1], .on_false = b[2]});
    draft.end(b[1], Jump{.target = b[0]});
    draft.end(b[2], draft.case_test({.place = {.root = local, .projections = {}}, .name = "ok"},
                                    b[3], b[4]));
    draft.end(b[3], ReturnTerminator{});
    draft.end(b[4], Unreachable{});
    // No edge leads to b5, and b6 is led to from b5 alone.
    draft.end(b[5], Branch{.condition = condition, .on_true = b[6], .on_false = b[3]});
    draft.end(b[6], Jump{.target = b[0]});
    EXPECT_EQ(reachable(draft.take()),
              (std::vector<bool>{true, true, true, true, true, false, false}));
}

}  // namespace
