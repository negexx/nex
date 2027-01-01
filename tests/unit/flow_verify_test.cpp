// The verifier of control-flow graphs (slice 7 spec, Verifier), on graphs written by hand: each
// fault alone, its valid neighbour, and the dominator tree that the rules stand on.
#include "analysis/analysis.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "flow_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <random>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using flow_fixture::Draft;
using nex::BinaryOp;
using nex::UnaryOp;
using nex::analysis::TypeKind;
using nex::analysis::TypeRef;
using nex::analysis::TypeTable;
using nex::analysis::flow::Access;
using nex::analysis::flow::Aggregate;
using nex::analysis::flow::AggregateKind;
using nex::analysis::flow::ArgumentMode;
using nex::analysis::flow::Begin;
using nex::analysis::flow::BinaryInstr;
using nex::analysis::flow::BlockId;
using nex::analysis::flow::Branch;
using nex::analysis::flow::CalleeKind;
using nex::analysis::flow::CallInstr;
using nex::analysis::flow::CaseTest;
using nex::analysis::flow::Const;
using nex::analysis::flow::DefaultValue;
using nex::analysis::flow::EndScope;
using nex::analysis::flow::Graph;
using nex::analysis::flow::Init;
using nex::analysis::flow::Jump;
using nex::analysis::flow::LocalId;
using nex::analysis::flow::LocalKind;
using nex::analysis::flow::OpenValue;
using nex::analysis::flow::Place;
using nex::analysis::flow::Problem;
using nex::analysis::flow::Projection;
using nex::analysis::flow::ProjectionKind;
using nex::analysis::flow::Read;
using nex::analysis::flow::ReturnTerminator;
using nex::analysis::flow::Root;
using nex::analysis::flow::Rule;
using nex::analysis::flow::Store;
using nex::analysis::flow::TempId;
using nex::analysis::flow::TempKind;
using nex::analysis::flow::UnaryInstr;
using nex::analysis::flow::Unpack;
using nex::analysis::flow::Unpacked;
using nex::analysis::flow::Unreachable;
using nex::analysis::flow::verify;
using nex::analysis::flow::VerifyMode;
using nex::analysis::flow::Wrap;
using nex::analysis::flow::detail::Dominators;

// A span that covers nothing.
constexpr nex::Span kEmpty{.file = flow_fixture::kSpan.file, .begin = 1, .end = 1};

[[nodiscard]] constexpr std::string_view rule_word(Rule rule) noexcept {
    using enum Rule;
    switch (rule) {
        case structure:
            return "structure";
        case definitions:
            return "definitions";
        case scopes:
            return "scopes";
        case consumption:
            return "consumption";
        case spans:
            return "spans";
        case resolved:
            return "resolved";
    }
    return "?";
}

// The rule and the block of each problem, such as "scopes b1"; messages are free text.
[[nodiscard]] std::vector<std::string> problems(const Graph& graph, const TypeTable& types,
                                                VerifyMode mode = VerifyMode::built) {
    std::vector<std::string> found;
    for (const Problem& problem : verify(graph, types, mode)) {
        EXPECT_FALSE(problem.message.empty());
        found.push_back(std::format("{} {}", rule_word(problem.rule),
                                    problem.block ? std::format("b{}", problem.block->index)
                                                  : std::string{"graph"}));
    }
    return found;
}

using Found = std::vector<std::string>;

[[nodiscard]] Place bare(Root root) { return {.root = root, .projections = {}}; }

[[nodiscard]] Projection step(std::string_view name, std::uint32_t position = 0) {
    return {.kind = ProjectionKind::payload, .name = name, .position = position};
}

[[nodiscard]] Place inside(Root root, std::vector<Projection> steps) {
    return {.root = root, .projections = std::move(steps)};
}

// A table with one type, which is not Copy, so that what is drafted without a type has one.
[[nodiscard]] TypeTable one_type() {
    TypeTable types;
    types.of(TypeKind::file);
    return types;
}

// An instruction that makes a value of any type, such as an owned one.
[[nodiscard]] DefaultValue define(TempId temp) { return {.result = temp, .field = {.index = 0}}; }

// A test of a built-in case, which has no symbol.
[[nodiscard]] CaseTest is_case(Draft& draft, Place place, std::string_view name, BlockId match,
                               BlockId other) {
    return draft.case_test({.place = std::move(place), .name = name}, match, other);
}

[[nodiscard]] LocalId marked_local(Draft& draft, std::string_view name, TypeRef type = {}) {
    const LocalId local = draft.add_local(LocalKind::binding, name, type);
    draft.graph().locals[local.index].marked = true;
    return local;
}

// The first example of the spec:
// fn save(take file: File, n: usize) throws(IoError) { if n == 0 { return } file.close()? }
TEST(FlowVerify, AValidGraphHasNoProblem) {
    TypeTable types;
    const TypeRef usize = types.of(TypeKind::usize);
    const TypeRef file_type = types.of(TypeKind::file);
    const TypeRef error = types.of(TypeKind::io_error);
    Draft draft;
    const LocalId file = marked_local(draft, "file", file_type);
    const LocalId n = draft.add_local(LocalKind::parameter, "n", usize);
    const LocalId ret = draft.add_local(LocalKind::result, "", error);
    const TempId read = draft.add_temp(usize, false);
    const TempId zero = draft.add_temp(usize, false);
    const TempId equal = draft.add_temp(types.of(TypeKind::boolean), false);
    const TempId moved = draft.add_temp(file_type, true);
    const TempId closed = draft.add_temp(error, false);
    const TempId failed = draft.add_temp(error, false);
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    const BlockId b3 = draft.add_block();
    const BlockId b4 = draft.add_block();
    const BlockId c1 = draft.add_chain_block();
    const BlockId c2 = draft.add_chain_block();
    draft.emit(b0, Begin{.item = file});
    draft.emit(b0, Read{.result = read, .access = Access::copy, .place = bare(n)});
    draft.emit(b0, Const{.result = zero, .value = flow_fixture::kSpan});
    draft.emit(b0, BinaryInstr{.result = equal, .op = BinaryOp::equal, .lhs = read, .rhs = zero});
    draft.end(b0, Branch{.condition = equal, .on_true = b1, .on_false = b2});
    draft.emit(b1, Init{.local = ret, .value = std::nullopt, .wrap = Wrap::ok});
    draft.end(b1, Jump{.target = c2});
    draft.emit(b2, Begin{.item = moved});
    draft.emit(b2, Read{.result = moved, .access = Access::move, .place = bare(file)});
    draft.emit(
        b2, CallInstr{.result = closed,
                      .callee = draft.callee(
                          {.kind = CalleeKind::builtin_member, .owner = "File", .name = "close"}),
                      .arguments = {{.value = moved, .mode = ArgumentMode::take}},
                      .receiver = true});
    draft.end(b2, is_case(draft, bare(closed), "ok", b3, b4));
    draft.emit(b3, EndScope{.item = moved});
    draft.emit(b3, Init{.local = ret, .value = std::nullopt, .wrap = Wrap::ok});
    draft.end(b3, Jump{.target = c2});
    draft.emit(
        b4, Read{.result = failed, .access = Access::copy, .place = inside(closed, {step("err")})});
    draft.emit(b4, Init{.local = ret, .value = failed, .wrap = Wrap::err});
    draft.end(b4, Jump{.target = c1});
    draft.emit(c1, EndScope{.item = moved});
    draft.end(c1, Jump{.target = c2});
    draft.emit(c2, EndScope{.item = file});
    draft.end(c2, ReturnTerminator{});
    const Graph graph = draft.take();
    EXPECT_EQ(problems(graph, types), Found{});
    EXPECT_EQ(problems(graph, types, VerifyMode::resolved), Found{});
}

// Rule 1.

TEST(FlowVerify, NoBlocks) {
    const TypeTable types;
    EXPECT_EQ(problems(Draft{}.take(), types), Found{"structure graph"});
}

TEST(FlowVerify, ABlockWithoutTerminator) {
    const TypeTable types;
    Draft draft;
    draft.add_block();
    EXPECT_EQ(problems(draft.take(), types), Found{"structure b0"});
}

TEST(FlowVerify, AJumpToAMissingBlock) {
    const TypeTable types;
    Draft draft;
    const BlockId b0 = draft.add_block();
    draft.end(b0, Jump{.target = {.index = 5}});
    EXPECT_EQ(problems(draft.take(), types), Found{"structure b0"});
}

// What a graph keeps beside its instructions and blocks is named by a place in a list.
TEST(FlowVerify, APlaceOutsideASideTableIsReported) {
    const TypeTable types = one_type();
    Draft draft;
    const TempId made = draft.add_temp({}, false);
    const BlockId b0 = draft.add_block();
    draft.emit(b0, CallInstr{.callee = {.index = 7}, .arguments = {}});
    draft.emit(
        b0,
        Aggregate{.result = made, .kind = AggregateKind::open_case, .open_name = 7, .parts = {}});
    draft.end(b0, CaseTest{.subject = 7, .on_match = b0, .on_other = b0});
    EXPECT_EQ(problems(draft.take(), types),
              (Found{"structure b0", "structure b0", "structure b0"}));
}

// Every ID that points outside its table is reported and never used as an index.
TEST(FlowVerify, AnIdOutsideItsTableIsReported) {
    const LocalId no_local{.index = 7};
    const TempId no_temp{.index = 7};
    const BlockId nowhere{.index = 7};
    {
        SCOPED_TRACE("instructions");
        const TypeTable types;
        Draft draft;
        const BlockId b0 = draft.add_block();
        draft.emit(b0, Begin{.item = no_local});
        draft.emit(b0, EndScope{.item = no_temp});
        draft.emit(b0, Const{.result = no_temp, .value = true});
        draft.emit(b0, Init{.local = no_local, .value = std::nullopt});
        draft.emit(b0, Store{.place = {.root = no_local,
                                       .projections = {{.kind = ProjectionKind::element,
                                                        .name = {},
                                                        .index = no_temp}}},
                             .value = no_temp});
        draft.end(b0, ReturnTerminator{});
        EXPECT_EQ(problems(draft.take(), types),
                  (Found{"structure b0", "structure b0", "structure b0", "structure b0",
                         "structure b0", "structure b0", "structure b0"}));
    }
    {
        SCOPED_TRACE("terminators");
        const TypeTable types;
        Draft draft;
        const BlockId b0 = draft.add_block();
        const BlockId b1 = draft.add_block();
        const BlockId b2 = draft.add_block();
        draft.end(b0, Branch{.condition = no_temp, .on_true = b1, .on_false = nowhere});
        draft.end(b1, is_case(draft, bare(no_temp), "ok", nowhere, b2));
        draft.end(b2, Jump{.target = b0});
        EXPECT_EQ(problems(draft.take(), types),
                  (Found{"structure b0", "structure b0", "structure b1", "structure b1"}));
    }
    {
        SCOPED_TRACE("the graph's own");
        const TypeTable types;
        Draft draft;
        const TypeRef none{.index = 99};
        draft.add_local(LocalKind::binding, "x", none);
        draft.add_temp(none, false);
        draft.graph().parameters = {no_local};
        draft.graph().result = no_local;
        const BlockId b0 = draft.add_block();
        draft.end(b0, ReturnTerminator{});
        EXPECT_EQ(problems(draft.take(), types), (Found{"structure graph", "structure graph",
                                                        "structure graph", "structure graph"}));
    }
}

// The origin of a result is one of the arguments of its call.
TEST(FlowVerify, AnOriginOutsideTheArgumentsIsReported) {
    TypeTable types;
    const TypeRef boolean = types.of(TypeKind::boolean);
    for (const auto& [origin, expected] :
         {std::pair{0U, Found{}}, std::pair{1U, Found{}}, std::pair{2U, Found{"structure b0"}}}) {
        Draft draft;
        const TempId value = draft.add_temp(boolean, false);
        const TempId made = draft.add_temp(boolean, false);
        const BlockId b0 = draft.add_block();
        draft.emit(b0, Const{.result = value, .value = true});
        draft.emit(b0, CallInstr{.result = made,
                                 .callee = draft.callee(
                                     {.kind = CalleeKind::function, .owner = {}, .name = {}}),
                                 .arguments = {{.value = value, .mode = ArgumentMode::read},
                                               {.value = value, .mode = ArgumentMode::read}},
                                 .origin = origin});
        draft.end(b0, ReturnTerminator{});
        EXPECT_EQ(problems(draft.take(), types), expected) << origin;
    }
}

// An element needs the temporary that holds its index, wherever a place stands.
TEST(FlowVerify, AnElementWithoutAnIndexIsMalformed) {
    TypeTable types;
    const TypeRef boolean = types.of(TypeKind::boolean);
    const Projection missing{.kind = ProjectionKind::element, .name = {}};
    for (const VerifyMode mode : {VerifyMode::built, VerifyMode::resolved}) {
        SCOPED_TRACE(mode == VerifyMode::built ? "built" : "resolved");
        {
            SCOPED_TRACE("a read");
            Draft draft;
            const LocalId x = draft.add_local(LocalKind::binding, "x", boolean);
            const TempId value = draft.add_temp(boolean, false);
            const BlockId b0 = draft.add_block();
            draft.emit(
                b0, Read{.result = value, .access = Access::copy, .place = inside(x, {missing})});
            draft.end(b0, ReturnTerminator{});
            EXPECT_EQ(problems(draft.take(), types, mode), Found{"structure b0"});
        }
        {
            SCOPED_TRACE("a store");
            Draft draft;
            const LocalId x = draft.add_local(LocalKind::binding, "x", boolean);
            const TempId value = draft.add_temp(boolean, false);
            const BlockId b0 = draft.add_block();
            draft.emit(b0, Const{.result = value, .value = true});
            draft.emit(b0, Store{.place = inside(x, {missing}), .value = value});
            draft.end(b0, ReturnTerminator{});
            EXPECT_EQ(problems(draft.take(), types, mode), Found{"structure b0"});
        }
        {
            SCOPED_TRACE("a case test, deep in a place");
            Draft draft;
            const LocalId x = draft.add_local(LocalKind::binding, "x", boolean);
            const BlockId b0 = draft.add_block();
            const BlockId b1 = draft.add_block();
            draft.end(b0, is_case(draft, inside(x, {step("ok"), missing}), "ok", b1, b1));
            draft.end(b1, ReturnTerminator{});
            EXPECT_EQ(problems(draft.take(), types, mode), Found{"structure b0"});
        }
    }
    SCOPED_TRACE("the neighbour with an index");
    Draft draft;
    const LocalId x = draft.add_local(LocalKind::binding, "x", boolean);
    const TempId index = draft.add_temp(boolean, false);
    const TempId value = draft.add_temp(boolean, false);
    const BlockId b0 = draft.add_block();
    draft.emit(b0, Const{.result = index, .value = true});
    draft.emit(b0, Read{.result = value,
                        .access = Access::copy,
                        .place = inside(
                            x, {{.kind = ProjectionKind::element, .name = {}, .index = index}})});
    draft.end(b0, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{});
}

// Rule 2.

TEST(FlowVerify, ATemporaryDefinedTwice) {
    TypeTable types;
    Draft draft;
    const TempId value = draft.add_temp(types.of(TypeKind::boolean), false);
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    draft.emit(b0, Const{.result = value, .value = true});
    draft.end(b0, Jump{.target = b1});
    draft.emit(b1, Const{.result = value, .value = false});
    draft.end(b1, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"definitions b1"});
}

TEST(FlowVerify, AUseNotDominatedByItsDefinition) {
    TypeTable types;
    Draft draft;
    const TypeRef boolean = types.of(TypeKind::boolean);
    const TempId condition = draft.add_temp(boolean, false);
    const TempId value = draft.add_temp(boolean, false);
    const TempId negated = draft.add_temp(boolean, false);
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    const BlockId b3 = draft.add_block();
    draft.emit(b0, Const{.result = condition, .value = true});
    draft.end(b0, Branch{.condition = condition, .on_true = b1, .on_false = b2});
    draft.emit(b1, Const{.result = value, .value = true});
    draft.end(b1, Jump{.target = b3});
    draft.end(b2, Jump{.target = b3});
    draft.emit(b3, UnaryInstr{.result = negated, .op = UnaryOp::logical_not, .operand = value});
    draft.end(b3, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"definitions b3"});
}

TEST(FlowVerify, AUseBeforeItsDefinitionInOneBlock) {
    TypeTable types;
    Draft draft;
    const TypeRef boolean = types.of(TypeKind::boolean);
    const TempId value = draft.add_temp(boolean, false);
    const TempId negated = draft.add_temp(boolean, false);
    const BlockId b0 = draft.add_block();
    draft.emit(b0, UnaryInstr{.result = negated, .op = UnaryOp::logical_not, .operand = value});
    draft.emit(b0, Const{.result = value, .value = true});
    draft.end(b0, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"definitions b0"});
}

TEST(FlowVerify, AnInstructionThatReadsItsOwnResult) {
    TypeTable types;
    Draft draft;
    const TempId value = draft.add_temp(types.of(TypeKind::boolean), false);
    const BlockId b0 = draft.add_block();
    draft.emit(b0, UnaryInstr{.result = value, .op = UnaryOp::logical_not, .operand = value});
    draft.end(b0, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"definitions b0"});
}

TEST(FlowVerify, ATemporaryThatNoInstructionDefines) {
    TypeTable types;
    const TypeRef boolean = types.of(TypeKind::boolean);
    {
        SCOPED_TRACE("read by a terminator");
        Draft draft;
        const TempId condition = draft.add_temp(boolean, false);
        const BlockId b0 = draft.add_block();
        const BlockId b1 = draft.add_block();
        draft.end(b0, Branch{.condition = condition, .on_true = b1, .on_false = b1});
        draft.end(b1, ReturnTerminator{});
        EXPECT_EQ(problems(draft.take(), types), Found{"definitions b0"});
    }
    {
        SCOPED_TRACE("named by nothing");
        Draft draft;
        draft.add_temp(boolean, false);
        const BlockId b0 = draft.add_block();
        draft.end(b0, ReturnTerminator{});
        EXPECT_EQ(problems(draft.take(), types), Found{"definitions graph"});
    }
}

// A temporary that one branch makes is begun before the branch, and ended where the branches have
// joined: neither marker is a use, so neither has to follow the definition.
TEST(FlowVerify, EndScopeIsNoUse) {
    TypeTable types;
    Draft draft;
    const TempId condition = draft.add_temp(types.of(TypeKind::boolean), false);
    const TempId made = draft.add_temp(types.of(TypeKind::file), true);
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    draft.emit(b0, Const{.result = condition, .value = true});
    draft.emit(b0, Begin{.item = made});
    draft.end(b0, Branch{.condition = condition, .on_true = b1, .on_false = b2});
    draft.emit(b1, define(made));
    draft.end(b1, Jump{.target = b2});
    draft.emit(b2, EndScope{.item = made});
    draft.end(b2, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{});
}

// Rule 3.

TEST(FlowVerify, StacksDifferAtAJoin) {
    TypeTable types;
    Draft draft;
    const TempId condition = draft.add_temp(types.of(TypeKind::boolean), false);
    const LocalId x = marked_local(draft, "x");
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    const BlockId b3 = draft.add_block();
    draft.emit(b0, Const{.result = condition, .value = true});
    draft.end(b0, Branch{.condition = condition, .on_true = b1, .on_false = b2});
    draft.emit(b1, Begin{.item = x});
    draft.end(b1, Jump{.target = b3});
    draft.end(b2, Jump{.target = b3});
    draft.end(b3, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"scopes b3"});
}

// b0 to a head that branches to a body, which begins x and goes back, or to the return.
[[nodiscard]] Graph loop(TypeTable& types, bool body_ends) {
    Draft draft;
    const TempId condition = draft.add_temp(types.of(TypeKind::boolean), false);
    const LocalId x = marked_local(draft, "x");
    const BlockId entry = draft.add_block();
    const BlockId head = draft.add_block();
    const BlockId body = draft.add_block();
    const BlockId after = draft.add_block();
    draft.emit(entry, Const{.result = condition, .value = true});
    draft.end(entry, Jump{.target = head});
    draft.end(head, Branch{.condition = condition, .on_true = body, .on_false = after});
    draft.emit(body, Begin{.item = x});
    if (body_ends) {
        draft.emit(body, EndScope{.item = x});
    }
    draft.end(body, Jump{.target = head});
    draft.end(after, ReturnTerminator{});
    return draft.take();
}

TEST(FlowVerify, ALoopEndsWhatItBegins) {
    TypeTable types;
    EXPECT_EQ(problems(loop(types, true), types), Found{});
    EXPECT_EQ(problems(loop(types, false), types), Found{"scopes b1"});
}

TEST(FlowVerify, AnEndScopeOutOfOrder) {
    const TypeTable types = one_type();
    Draft draft;
    const LocalId a = marked_local(draft, "a");
    const LocalId b = marked_local(draft, "b");
    const BlockId b0 = draft.add_block();
    draft.emit(b0, Begin{.item = a});
    draft.emit(b0, Begin{.item = b});
    draft.emit(b0, EndScope{.item = a});
    draft.emit(b0, EndScope{.item = b});
    draft.end(b0, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"scopes b0"});
}

TEST(FlowVerify, AnEndScopeOfWhatIsNotOpen) {
    const TypeTable types = one_type();
    Draft draft;
    const LocalId x = marked_local(draft, "x");
    const BlockId b0 = draft.add_block();
    draft.emit(b0, EndScope{.item = x});
    draft.end(b0, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"scopes b0"});
}

TEST(FlowVerify, AMarkedItemUsedAfterItsEnd) {
    TypeTable types;
    Draft draft;
    const TypeRef boolean = types.of(TypeKind::boolean);
    const TempId copy = draft.add_temp(boolean, false);
    const LocalId x = marked_local(draft, "x", boolean);
    const BlockId b0 = draft.add_block();
    draft.emit(b0, Begin{.item = x});
    draft.emit(b0, EndScope{.item = x});
    draft.emit(b0, Read{.result = copy, .access = Access::copy, .place = bare(x)});
    draft.end(b0, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"scopes b0"});
}

TEST(FlowVerify, AnOwnedTemporaryThatIsNeverBegun) {
    TypeTable types;
    Draft draft;
    const TempId made = draft.add_temp(types.of(TypeKind::file), true);
    const BlockId b0 = draft.add_block();
    draft.emit(b0, define(made));
    draft.end(b0, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"scopes b0"});
}

TEST(FlowVerify, ReturnWithAnOpenItem) {
    const TypeTable types = one_type();
    Draft draft;
    const LocalId x = marked_local(draft, "x");
    const BlockId b0 = draft.add_block();
    draft.emit(b0, Begin{.item = x});
    draft.end(b0, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"scopes b0"});
}

TEST(FlowVerify, ABeginOfAnOpenItem) {
    const TypeTable types = one_type();
    Draft draft;
    const LocalId x = marked_local(draft, "x");
    const BlockId b0 = draft.add_block();
    draft.emit(b0, Begin{.item = x});
    draft.emit(b0, Begin{.item = x});
    draft.emit(b0, EndScope{.item = x});
    draft.emit(b0, EndScope{.item = x});
    draft.end(b0, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{"scopes b0"});
}

// Rule 4.

TEST(FlowVerify, AnOwnedTemporaryConsumedTwice) {
    TypeTable types;
    const TypeRef file = types.of(TypeKind::file);
    {
        SCOPED_TRACE("two inits");
        Draft draft;
        const TempId made = draft.add_temp(file, true);
        const LocalId x = draft.add_local(LocalKind::binding, "x", file);
        const BlockId b0 = draft.add_block();
        const BlockId b1 = draft.add_block();
        draft.emit(b0, Begin{.item = made});
        draft.emit(b0, define(made));
        draft.emit(b0, Init{.local = x, .value = made});
        draft.end(b0, Jump{.target = b1});
        draft.emit(b1, Init{.local = x, .value = made});
        draft.emit(b1, EndScope{.item = made});
        draft.end(b1, ReturnTerminator{});
        EXPECT_EQ(problems(draft.take(), types), Found{"consumption b1"});
    }
    {
        SCOPED_TRACE("two operands of one instruction");
        Draft draft;
        const TempId made = draft.add_temp(file, true);
        const TempId pair = draft.add_temp(file, false);
        const BlockId b0 = draft.add_block();
        draft.emit(b0, Begin{.item = made});
        draft.emit(b0, define(made));
        draft.emit(b0,
                   Aggregate{.result = pair,
                             .kind = AggregateKind::array,
                             .parts = {{.value = made, .name = {}}, {.value = made, .name = {}}}});
        draft.emit(b0, EndScope{.item = made});
        draft.end(b0, ReturnTerminator{});
        EXPECT_EQ(problems(draft.take(), types), Found{"consumption b0"});
    }
    {
        SCOPED_TRACE("taken and read by one call");
        Draft draft;
        const TempId made = draft.add_temp(file, true);
        const BlockId b0 = draft.add_block();
        draft.emit(b0, Begin{.item = made});
        draft.emit(b0, define(made));
        draft.emit(b0, CallInstr{.callee = draft.callee({}),
                                 .arguments = {{.value = made, .mode = ArgumentMode::take},
                                               {.value = made, .mode = ArgumentMode::read}}});
        draft.emit(b0, EndScope{.item = made});
        draft.end(b0, ReturnTerminator{});
        EXPECT_EQ(problems(draft.take(), types), Found{"consumption b0"});
    }
}

// b0 makes %2 and branches; b1 consumes it, b2 does not; b3 borrows it. With the borrow in b2
// instead, every other use dominates the consumption or is on another path from it.
[[nodiscard]] Graph consumed_on_one_side(TypeTable& types, bool borrow_after) {
    const TypeRef file = types.of(TypeKind::file);
    Draft draft;
    const TempId condition = draft.add_temp(types.of(TypeKind::boolean), false);
    const TempId made = draft.add_temp(file, true);
    const TempId loan = draft.add_temp(file, false);
    const LocalId x = draft.add_local(LocalKind::binding, "x", file);
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    const BlockId b3 = draft.add_block();
    const Read borrow{.result = loan, .access = Access::borrow_read, .place = bare(made)};
    draft.emit(b0, Const{.result = condition, .value = true});
    draft.emit(b0, Begin{.item = made});
    draft.emit(b0, define(made));
    if (!borrow_after) {
        draft.emit(b0, borrow);
    }
    draft.end(b0, Branch{.condition = condition, .on_true = b1, .on_false = b2});
    draft.emit(b1, Init{.local = x, .value = made});
    draft.end(b1, Jump{.target = b3});
    draft.end(b2, Jump{.target = b3});
    if (borrow_after) {
        draft.emit(b3, borrow);
    }
    draft.emit(b3, EndScope{.item = made});
    draft.end(b3, ReturnTerminator{});
    return draft.take();
}

TEST(FlowVerify, AUseAfterTheConsumptionThatDoesNotDominateIt) {
    TypeTable types;
    EXPECT_EQ(problems(consumed_on_one_side(types, false), types), Found{});
    EXPECT_EQ(problems(consumed_on_one_side(types, true), types), Found{"consumption b3"});
}

// A Result in %1, made and begun in b0, which ends with that terminator. b1 and b2 are its edges.
struct Tested {
    Draft draft{};
    TempId value{};
    TempId payload{};
    BlockId b0{};
    BlockId b1{};
    BlockId b2{};
};

[[nodiscard]] Tested result_in_three_blocks(TypeTable& types) {
    Tested tested;
    Draft& draft = tested.draft;
    tested.value = draft.add_temp(types.of(TypeKind::file), true);
    tested.payload = draft.add_temp(types.of(TypeKind::file), true);
    tested.b0 = draft.add_block();
    tested.b1 = draft.add_block();
    tested.b2 = draft.add_block();
    draft.emit(tested.b0, Begin{.item = tested.value});
    draft.emit(tested.b0, define(tested.value));
    return tested;
}

// The payload leaves place in that block, and both temporaries end there.
void move_out(Tested& tested, BlockId block, Place place) {
    tested.draft.emit(block, Begin{.item = tested.payload});
    tested.draft.emit(
        block, Read{.result = tested.payload, .access = Access::move, .place = std::move(place)});
    tested.draft.emit(block, EndScope{.item = tested.payload});
}

// b0 tests %1 for name, and the edge in b1 or b2 takes the payload of taken.
[[nodiscard]] Graph moved_on_an_edge(TypeTable& types, std::string_view name,
                                     std::string_view taken, bool on_match) {
    Tested tested = result_in_three_blocks(types);
    tested.draft.end(tested.b0,
                     is_case(tested.draft, bare(tested.value), name, tested.b1, tested.b2));
    move_out(tested, on_match ? tested.b1 : tested.b2, inside(tested.value, {step(taken)}));
    for (const BlockId block : {tested.b1, tested.b2}) {
        tested.draft.emit(block, EndScope{.item = tested.value});
        tested.draft.end(block, ReturnTerminator{});
    }
    return tested.draft.take();
}

TEST(FlowVerify, APayloadMovedWithoutItsTest) {
    TypeTable types;
    Tested tested = result_in_three_blocks(types);
    move_out(tested, tested.b0, inside(tested.value, {step("ok")}));
    tested.draft.emit(tested.b0, EndScope{.item = tested.value});
    tested.draft.end(tested.b0, ReturnTerminator{});
    tested.draft.end(tested.b1, Unreachable{});
    tested.draft.end(tested.b2, Unreachable{});
    EXPECT_EQ(problems(tested.draft.take(), types), Found{"consumption b0"});
}

TEST(FlowVerify, APayloadMovedOnTheWrongEdge) {
    TypeTable types;
    EXPECT_EQ(problems(moved_on_an_edge(types, "ok", "ok", true), types), Found{});
    EXPECT_EQ(problems(moved_on_an_edge(types, "ok", "ok", false), types), Found{"consumption b2"});
    EXPECT_EQ(problems(moved_on_an_edge(types, "ok", "err", true), types), Found{"consumption b1"});
}

TEST(FlowVerify, TheOtherCaseOfResultGuardsTheFailureEdge) {
    TypeTable types;
    EXPECT_EQ(problems(moved_on_an_edge(types, "err", "ok", false), types), Found{});
    EXPECT_EQ(problems(moved_on_an_edge(types, "ok", "err", false), types), Found{});
    EXPECT_EQ(problems(moved_on_an_edge(types, "none", "some", false), types), Found{});
    // A user case, by any name, has a symbol, and its failure edge says nothing of the others.
    Tested tested = result_in_three_blocks(types);
    const CaseTest test = is_case(tested.draft, bare(tested.value), "err", tested.b1, tested.b2);
    tested.draft.graph().case_subjects[test.subject].symbol = nex::names::SymbolId{.index = 0};
    tested.draft.end(tested.b0, test);
    move_out(tested, tested.b2, inside(tested.value, {step("ok")}));
    for (const BlockId block : {tested.b1, tested.b2}) {
        tested.draft.emit(block, EndScope{.item = tested.value});
        tested.draft.end(block, ReturnTerminator{});
    }
    EXPECT_EQ(problems(tested.draft.take(), types), Found{"consumption b2"});
}

// A test holds in the blocks that its edge dominates, and in no join after them.
TEST(FlowVerify, ATestHoldsOnlyWhereItsEdgeDominates) {
    TypeTable types;
    for (const bool other_edge_joins : {false, true}) {
        SCOPED_TRACE(other_edge_joins);
        Tested tested = result_in_three_blocks(types);
        Draft& draft = tested.draft;
        const BlockId b3 = draft.add_block();
        draft.end(tested.b0, is_case(tested.draft, bare(tested.value), "ok", tested.b1, tested.b2));
        draft.end(tested.b1, Jump{.target = b3});
        if (other_edge_joins) {
            draft.end(tested.b2, Jump{.target = b3});
        } else {
            draft.emit(tested.b2, EndScope{.item = tested.value});
            draft.end(tested.b2, ReturnTerminator{});
        }
        move_out(tested, b3, inside(tested.value, {step("ok")}));
        draft.emit(b3, EndScope{.item = tested.value});
        draft.end(b3, ReturnTerminator{});
        EXPECT_EQ(problems(draft.take(), types),
                  other_edge_joins ? Found{"consumption b3"} : Found{});
    }
}

// Both edges of one test lead to one block, which therefore knows nothing.
TEST(FlowVerify, TwoEdgesOfOneTestIntoABlockHoldNothing) {
    TypeTable types;
    Tested tested = result_in_three_blocks(types);
    tested.draft.end(tested.b0,
                     is_case(tested.draft, bare(tested.value), "ok", tested.b1, tested.b1));
    move_out(tested, tested.b1, inside(tested.value, {step("ok")}));
    tested.draft.emit(tested.b1, EndScope{.item = tested.value});
    tested.draft.end(tested.b1, ReturnTerminator{});
    tested.draft.end(tested.b2, Unreachable{});
    EXPECT_EQ(problems(tested.draft.take(), types), Found{"consumption b1"});
}

// %1.some.a.0 is moved after both tests of a nested pattern, one level after the other.
[[nodiscard]] Graph nested(TypeTable& types, std::string_view outer, std::uint32_t position) {
    Tested tested = result_in_three_blocks(types);
    Draft& draft = tested.draft;
    const BlockId b3 = draft.add_block();
    draft.end(tested.b0, is_case(tested.draft, bare(tested.value), outer, tested.b1, tested.b2));
    const CaseTest inner =
        is_case(draft, inside(tested.value, {step("some", position)}), "a", b3, tested.b2);
    draft.graph().case_subjects[inner.subject].symbol = nex::names::SymbolId{.index = 0};
    draft.end(tested.b1, inner);
    move_out(tested, b3, inside(tested.value, {step("some"), step("a")}));
    for (const BlockId block : {tested.b2, b3}) {
        draft.emit(block, EndScope{.item = tested.value});
        draft.end(block, ReturnTerminator{});
    }
    return draft.take();
}

TEST(FlowVerify, ANestedPayloadNeedsEachOfItsTests) {
    TypeTable types;
    EXPECT_EQ(problems(nested(types, "some", 0), types), Found{});
    // The outer test is of another case.
    EXPECT_EQ(problems(nested(types, "other", 0), types), Found{"consumption b3"});
    // The inner test is of another position of the outer payload.
    EXPECT_EQ(problems(nested(types, "some", 1), types), Found{"consumption b3"});
}

// An Unpack takes payloads too (ADR 0056, rows 25 and 29).

// The scrutinee $1 and two bindings.
struct Scrutinee {
    Draft draft{};
    LocalId source{};
    LocalId a{};
    LocalId b{};
    BlockId b0{};
};

[[nodiscard]] Scrutinee scrutinee(LocalKind kind = LocalKind::scrutinee) {
    Scrutinee made;
    made.source = made.draft.add_local(kind, "");
    made.a = made.draft.add_local(LocalKind::binding, "a");
    made.b = made.draft.add_local(LocalKind::binding, "b");
    made.b0 = made.draft.add_block();
    return made;
}

// The problems of one block that only unpacks and returns.
[[nodiscard]] Found unpacked_without_a_test(Scrutinee made, std::vector<Unpacked> parts) {
    made.draft.emit(made.b0, Unpack{.source = made.source, .parts = std::move(parts)});
    made.draft.end(made.b0, ReturnTerminator{});
    return problems(made.draft.take(), one_type());
}

TEST(FlowVerify, AnUnpackedPayloadWithoutItsTestIsRefused) {
    Scrutinee bound = scrutinee();
    const LocalId a = bound.a;
    EXPECT_EQ(unpacked_without_a_test(std::move(bound), {{.path = {step("ok")}, .binding = a}}),
              Found{"consumption b0"});
    // A part that is cleaned needs its test as one that is bound does.
    EXPECT_EQ(unpacked_without_a_test(scrutinee(), {{.path = {step("ok")}}}),
              Found{"consumption b0"});
}

TEST(FlowVerify, TheWholeValueAndNoPartNeedNoTest) {
    EXPECT_EQ(unpacked_without_a_test(scrutinee(), {{.path = {}}}), Found{});
    EXPECT_EQ(unpacked_without_a_test(scrutinee(), {}), Found{});
}

// b0 tests $1 for name, and the edge in b1 or b2 unpacks the payload of taken.
[[nodiscard]] Found unpacked_on_an_edge(std::string_view name, std::string_view taken,
                                        bool on_match) {
    Scrutinee made = scrutinee();
    Draft& draft = made.draft;
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    draft.end(made.b0, is_case(draft, bare(made.source), name, b1, b2));
    draft.emit(on_match ? b1 : b2, Unpack{.source = made.source,
                                          .parts = {{.path = {step(taken)}, .binding = made.a}}});
    draft.end(b1, ReturnTerminator{});
    draft.end(b2, ReturnTerminator{});
    return problems(draft.take(), one_type());
}

TEST(FlowVerify, AnUnpackedPayloadNeedsTheTestOfItsEdge) {
    EXPECT_EQ(unpacked_on_an_edge("ok", "ok", true), Found{});
    EXPECT_EQ(unpacked_on_an_edge("ok", "err", false), Found{});
    EXPECT_EQ(unpacked_on_an_edge("ok", "ok", false), Found{"consumption b2"});
    EXPECT_EQ(unpacked_on_an_edge("ok", "err", true), Found{"consumption b1"});
}

// b0 finds $1 to be some, and b1 finds its payload to be a, whose two payloads b2 unpacks. Without
// the second test, b1 goes on to b2 either way.
[[nodiscard]] Found unpacked_nested(bool inner_test, std::string_view second) {
    Scrutinee made = scrutinee();
    Draft& draft = made.draft;
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    const BlockId b3 = draft.add_block();
    draft.end(made.b0, is_case(draft, bare(made.source), "some", b1, b3));
    if (inner_test) {
        draft.end(b1, is_case(draft, inside(made.source, {step("some")}), "a", b2, b3));
    } else {
        draft.end(b1, Jump{.target = b2});
    }
    draft.emit(b2, Unpack{.source = made.source,
                          .parts = {{.path = {step("some"), step("a")}, .binding = made.a},
                                    {.path = {step("some"), step(second, 1)}}}});
    draft.end(b2, ReturnTerminator{});
    draft.end(b3, ReturnTerminator{});
    return problems(draft.take(), one_type());
}

TEST(FlowVerify, EachUnpackedPayloadNeedsEachOfItsTests) {
    EXPECT_EQ(unpacked_nested(true, "a"), Found{});
    EXPECT_EQ(unpacked_nested(false, "a"), (Found{"consumption b2", "consumption b2"}));
    // The second part alone is of a case that no test has found.
    EXPECT_EQ(unpacked_nested(true, "other"), Found{"consumption b2"});
}

TEST(FlowVerify, AnUnpackSourceIsAScrutineeOrAJoin) {
    EXPECT_EQ(unpacked_without_a_test(scrutinee(LocalKind::join), {}), Found{});
    EXPECT_EQ(unpacked_without_a_test(scrutinee(LocalKind::binding), {}), Found{"structure b0"});
    Scrutinee missing = scrutinee();
    missing.source = {.index = 9};
    EXPECT_EQ(unpacked_without_a_test(std::move(missing), {}), Found{"structure b0"});
}

TEST(FlowVerify, AnUnpackBindsDistinctBindings) {
    Scrutinee twice = scrutinee();
    const LocalId a = twice.a;
    EXPECT_EQ(
        unpacked_without_a_test(std::move(twice), {{.path = {step("both", 0)}, .binding = a},
                                                   {.path = {step("both", 1)}, .binding = a}}),
        Found{"structure b0"});
    Scrutinee itself = scrutinee();
    const LocalId source = itself.source;
    EXPECT_EQ(unpacked_without_a_test(std::move(itself), {{.path = {}, .binding = source}}),
              Found{"structure b0"});
    EXPECT_EQ(unpacked_without_a_test(scrutinee(), {{.path = {}, .binding = LocalId{.index = 9}}}),
              Found{"structure b0"});
}

TEST(FlowVerify, AnUnpackTakesPayloadsThatDoNotOverlap) {
    const auto found = [](std::vector<Unpacked> parts) {
        return unpacked_without_a_test(scrutinee(), std::move(parts));
    };
    EXPECT_EQ(found({{.path = {{.kind = ProjectionKind::field, .name = "x"}}}}),
              Found{"structure b0"});
    // The same part twice, apart in the list.
    EXPECT_EQ(found({{.path = {step("both", 0)}},
                     {.path = {step("both", 1)}},
                     {.path = {step("both", 0)}}}),
              Found{"structure b0"});
    // A part and a part of it, in either order.
    EXPECT_EQ(found({{.path = {step("some"), step("a")}}, {.path = {step("some")}}}),
              Found{"structure b0"});
    EXPECT_EQ(found({{.path = {}}, {.path = {step("some")}}}), Found{"structure b0"});
}

// An Unpack names its locals, so each must be open where it stands.
TEST(FlowVerify, AnUnpackUsesItsLocals) {
    for (const bool source : {false, true}) {
        SCOPED_TRACE(source);
        Scrutinee made = scrutinee();
        made.draft.graph().locals[(source ? made.source : made.a).index].marked = true;
        const LocalId a = made.a;
        EXPECT_EQ(unpacked_without_a_test(std::move(made), {{.path = {}, .binding = a}}),
                  Found{"scopes b0"});
    }
}

// A lent binding holds a loan of a payload (ADR 0056, row 24).

// The loan %1 of a parameter, which b0 tests for some. The edge in b1 or b2 borrows the payload of
// taken in %2, which it gives to the binding a.
struct Lending {
    std::optional<nex::AccessMode> mode = nex::AccessMode::read;
    Access access = Access::borrow_read;
    std::string_view taken = "some";
    bool on_match = true;
    TempKind given = TempKind::loan;
    bool has_value = true;
    Wrap wrap = Wrap::none;
    std::optional<nex::AccessMode> bound = std::nullopt;  // the mode of a, where not that
    bool whole = false;                                   // all of %1 is borrowed in %2
    bool apart = false;                                   // something stands before the init
    std::vector<TypeKind> type{TypeKind::file};           // of a, each the argument of the last
};

[[nodiscard]] Found lending(const Lending& lending) {
    TypeTable types = one_type();
    TypeRef type{};
    for (const TypeKind kind : lending.type | std::views::reverse) {
        const bool wraps = kind == TypeKind::option || kind == TypeKind::view;
        nex::analysis::TypeData data{};
        data.kind = kind;
        data.arguments = wraps ? types.list({&type, 1}) : data.arguments;
        type = types.intern(data);
    }
    Draft draft;
    const LocalId x = draft.add_local(LocalKind::parameter, "x");
    const LocalId a = draft.add_local(LocalKind::lent, "a", type);
    draft.graph().locals[a.index].mode = lending.bound ? lending.bound : lending.mode;
    draft.graph().parameters.push_back(x);
    const TempId whole = draft.add_temp({}, false);
    const TempId payload = draft.add_temp({}, false);
    draft.graph().temps[whole.index].kind = TempKind::loan;
    draft.graph().temps[payload.index].kind = lending.given;
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    draft.emit(b0, Read{.result = whole, .access = lending.access, .place = bare(x)});
    draft.end(b0, is_case(draft, bare(whole), "some", b1, b2));
    const BlockId arm = lending.on_match ? b1 : b2;
    draft.emit(arm,
               Read{.result = payload,
                    .access = lending.access,
                    .pattern = true,
                    .place = lending.whole ? bare(whole) : inside(whole, {step(lending.taken)})});
    if (lending.apart) {
        draft.emit(arm, Read{.result = draft.add_temp({}, false), .place = bare(whole)});
    }
    draft.emit(arm, Init{.local = a, .wrap = lending.wrap});
    if (lending.has_value) {
        std::get<Init>(draft.graph().blocks[arm.index].instructions.back().data).value = payload;
    }
    draft.end(b1, ReturnTerminator{});
    draft.end(b2, ReturnTerminator{});
    return problems(draft.take(), types);
}

TEST(FlowVerify, ALentPayloadNeedsTheTestOfItsEdge) {
    for (const Access access : {Access::borrow_read, Access::borrow_edit}) {
        const nex::AccessMode mode =
            access == Access::borrow_read ? nex::AccessMode::read : nex::AccessMode::edit;
        EXPECT_EQ(lending({.mode = mode, .access = access}), Found{});
        EXPECT_EQ(lending({.mode = mode, .access = access, .taken = "other"}),
                  Found{"consumption b1"});
        EXPECT_EQ(lending({.mode = mode, .access = access, .on_match = false}),
                  Found{"consumption b2"});
    }
}

TEST(FlowVerify, ALentBindingIsGivenALoan) {
    EXPECT_EQ(lending({.given = TempKind::value}), Found{"structure b1"});
    EXPECT_EQ(lending({.given = TempKind::static_view}), Found{"structure b1"});
    EXPECT_EQ(lending({.has_value = false}), Found{"structure b1"});
    EXPECT_EQ(lending({.wrap = Wrap::ok}), Found{"structure b1"});
}

// The loan is of a payload, in the mode of the binding, and is made right before it is given.
TEST(FlowVerify, ALentBindingIsGivenThePayloadInItsMode) {
    EXPECT_EQ(lending({.bound = nex::AccessMode::edit}), Found{"structure b1"});
    EXPECT_EQ(lending({.access = Access::borrow_edit}), Found{"structure b1"});
    EXPECT_EQ(lending({.access = Access::view_read}), Found{"structure b1"});
    EXPECT_EQ(lending({.whole = true}), Found{"structure b1"});
    EXPECT_EQ(lending({.apart = true}), Found{"structure b1"});
}

// A payload that is Copy is copied, and what it views then holds its source and not the scrutinee.
TEST(FlowVerify, ALentBindingIsOfWhatIsNotCopy) {
    using enum TypeKind;
    for (const std::vector<TypeKind>& type : std::vector<std::vector<TypeKind>>{
             {u8}, {str}, {view, u8}, {view, file}, {option, u8}, {option, view, file}}) {
        EXPECT_EQ(lending({.type = type}), Found{"structure graph"});
    }
    for (const std::vector<TypeKind>& type : std::vector<std::vector<TypeKind>>{
             {option, file}, {option, option, string}, {structure}, {generic_param}}) {
        EXPECT_EQ(lending({.type = type}), Found{});
    }
}

TEST(FlowVerify, ALentBindingIsReadOrEdit) {
    EXPECT_EQ(lending({.mode = std::nullopt}), Found{"structure graph"});
    EXPECT_EQ(lending({.mode = nex::AccessMode::implicit_read}), Found{"structure graph"});
    EXPECT_EQ(lending({.mode = nex::AccessMode::take}), Found{"structure graph"});
}

TEST(FlowVerify, AnUnpackOwnsWhatItBinds) {
    Scrutinee lent = scrutinee();
    const LocalId a = lent.a;
    lent.draft.graph().locals[a.index].kind = LocalKind::lent;
    lent.draft.graph().locals[a.index].mode = nex::AccessMode::read;
    EXPECT_EQ(unpacked_without_a_test(std::move(lent), {{.path = {}, .binding = a}}),
              Found{"structure b0"});
}

// Rule 5.

TEST(FlowVerify, AnEmptySpan) {
    TypeTable types;
    const TypeRef boolean = types.of(TypeKind::boolean);
    const auto graph = [boolean] {
        Draft draft;
        draft.add_local(LocalKind::binding, "x", boolean);
        const TempId value = draft.add_temp(boolean, false);
        const BlockId b0 = draft.add_block();
        draft.emit(b0, Const{.result = value, .value = true});
        draft.end(b0, ReturnTerminator{});
        return draft.take();
    };
    EXPECT_EQ(problems(graph(), types), Found{});
    {
        SCOPED_TRACE("a local");
        Graph faulty = graph();
        faulty.locals.front().span = kEmpty;
        EXPECT_EQ(problems(faulty, types), Found{"spans graph"});
    }
    {
        SCOPED_TRACE("a temp");
        Graph faulty = graph();
        faulty.temps.front().span = kEmpty;
        EXPECT_EQ(problems(faulty, types), Found{"spans graph"});
    }
    {
        SCOPED_TRACE("an instruction");
        Graph faulty = graph();
        faulty.blocks.front().instructions.front().span = kEmpty;
        EXPECT_EQ(problems(faulty, types), Found{"spans b0"});
    }
    {
        SCOPED_TRACE("a terminator");
        Graph faulty = graph();
        faulty.blocks.front().terminator_span = kEmpty;
        EXPECT_EQ(problems(faulty, types), Found{"spans b0"});
    }
    {
        SCOPED_TRACE("a block");
        Graph faulty = graph();
        faulty.blocks.front().span = kEmpty;
        EXPECT_EQ(problems(faulty, types), Found{"spans b0"});
    }
}

// Rule 6.

TEST(FlowVerify, OpenMarksPassBuiltAndFailResolved) {
    TypeTable types;
    const TypeRef open = types.of(TypeKind::handed_off);
    const TypeRef boolean = types.of(TypeKind::boolean);
    Draft draft;
    const LocalId x = draft.add_local(LocalKind::binding, "x", boolean);
    draft.add_local(LocalKind::binding, "y", open);
    const TempId transferred = draft.add_temp(boolean, false);
    const TempId accessed = draft.add_temp(boolean, false);
    const TempId called = draft.add_temp(boolean, false);
    const TempId made = draft.add_temp(boolean, false);
    const TempId field = draft.add_temp(boolean, false);
    const BlockId b0 = draft.add_block();
    draft.emit(b0, Read{.result = transferred, .access = Access::transfer_open, .place = bare(x)});
    draft.emit(b0, Read{.result = accessed, .access = Access::access_open, .place = bare(x)});
    draft.emit(
        b0, CallInstr{.result = called,
                      .callee = draft.callee({.kind = CalleeKind::open, .owner = {}, .name = "go"}),
                      .arguments = {{.value = accessed, .mode = ArgumentMode::open}}});
    draft.emit(b0, Aggregate{.result = made,
                             .kind = AggregateKind::open_case,
                             .open_name = draft.open_name("some"),
                             .parts = {}});
    draft.emit(b0, Read{.result = field,
                        .access = Access::copy,
                        .place = inside(x, {{.kind = ProjectionKind::open_field, .name = "v"}})});
    draft.end(b0, ReturnTerminator{});
    const Graph graph = draft.take();
    EXPECT_EQ(problems(graph, types), Found{});
    EXPECT_EQ(problems(graph, types, VerifyMode::resolved),
              (Found{"resolved graph", "resolved b0", "resolved b0", "resolved b0", "resolved b0",
                     "resolved b0"}));
}

// The other places that can hold a mark: an open argument of a known callee, and the place of a
// write or of a case test.
TEST(FlowVerify, OpenMarksInArgumentsStoresAndCaseTests) {
    TypeTable types;
    const TypeRef boolean = types.of(TypeKind::boolean);
    Draft draft;
    const LocalId x = draft.add_local(LocalKind::binding, "x", boolean);
    const TempId value = draft.add_temp(boolean, false);
    const Place field = inside(x, {{.kind = ProjectionKind::open_field, .name = "v"}});
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    draft.emit(b0, Const{.result = value, .value = true});
    draft.emit(b0,
               CallInstr{.callee = draft.callee(
                             {.kind = CalleeKind::builtin_member, .owner = "Vec", .name = "clear"}),
                         .arguments = {{.value = value, .mode = ArgumentMode::open}}});
    draft.emit(b0, Store{.place = field, .value = value});
    draft.end(b0, is_case(draft, field, "ok", b1, b1));
    draft.end(b1, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types, VerifyMode::resolved),
              (Found{"resolved b0", "resolved b0", "resolved b0"}));
}

// A value that is known once the types are.
TEST(FlowVerify, AnOpenValuePassesBuiltAndFailsResolved) {
    TypeTable types;
    const TypeRef boolean = types.of(TypeKind::boolean);
    Draft draft;
    const TempId value = draft.add_temp(boolean, false);
    const BlockId b0 = draft.add_block();
    draft.emit(b0, OpenValue{.result = value, .name = "T.zero"});
    draft.end(b0, ReturnTerminator{});
    const Graph graph = draft.take();
    EXPECT_EQ(problems(graph, types), Found{});
    EXPECT_EQ(problems(graph, types, VerifyMode::resolved), Found{"resolved b0"});
}

// An array length that is open (the checker makes none since slice 6) leaves a type open, as
// handed_off does, at any depth.
TEST(FlowVerify, AnOpenArrayLengthIsAnOpenType) {
    TypeTable types;
    const std::array<TypeRef, 1> element{types.of(TypeKind::u8)};
    const TypeRef open_array = types.intern({.kind = TypeKind::array,
                                             .arguments = types.list(element),
                                             .length = std::nullopt,
                                             .symbol = std::nullopt,
                                             .open_length = true});
    const TypeRef known_array = types.intern({.kind = TypeKind::array,
                                              .arguments = types.list(element),
                                              .length = std::uint64_t{2},
                                              .symbol = std::nullopt,
                                              .open_length = false});
    const auto wrapped = [&types](TypeRef part) {
        const std::array<TypeRef, 1> argument{part};
        return types.intern({.kind = TypeKind::option,
                             .arguments = types.list(argument),
                             .length = std::nullopt,
                             .symbol = std::nullopt,
                             .open_length = false});
    };
    Draft draft;
    draft.add_local(LocalKind::binding, "a", known_array);
    draft.add_local(LocalKind::binding, "b", open_array);
    draft.add_local(LocalKind::binding, "c", wrapped(known_array));
    draft.add_local(LocalKind::binding, "d", wrapped(open_array));
    const TempId temp = draft.add_temp(wrapped(open_array), false);
    const BlockId b0 = draft.add_block();
    draft.emit(b0, OpenValue{.result = temp, .name = "x"});
    draft.end(b0, ReturnTerminator{});
    const Graph graph = draft.take();
    EXPECT_EQ(problems(graph, types), Found{});
    // The locals b and d, the temporary and the value that defines it.
    EXPECT_EQ(problems(graph, types, VerifyMode::resolved),
              (Found{"resolved graph", "resolved graph", "resolved graph", "resolved b0"}));
}

// b2 is reached by no edge. It reads a temporary that nothing defines, takes a payload with no
// test, leaves x open and jumps into a block that has nothing open.
[[nodiscard]] Graph with_an_unreached_block(TypeTable& types) {
    Draft draft;
    const TypeRef file = types.of(TypeKind::file);
    const TempId undefined = draft.add_temp(file, true);
    const TempId taken = draft.add_temp(file, true);
    const LocalId x = marked_local(draft, "x", file);
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    draft.end(b0, Jump{.target = b1});
    draft.end(b1, ReturnTerminator{});
    draft.emit(b2, Begin{.item = x});
    draft.emit(b2, Init{.local = x, .value = undefined});
    draft.emit(b2, Init{.local = x, .value = undefined});
    draft.emit(
        b2,
        Read{.result = taken, .access = Access::move, .place = inside(undefined, {step("ok")})});
    draft.end(b2, Jump{.target = b1});
    return draft.take();
}

TEST(FlowVerify, UnreachedBlocksAreIgnoredForRulesTwoToFour) {
    TypeTable types;
    EXPECT_EQ(problems(with_an_unreached_block(types), types), Found{});
}

TEST(FlowVerify, UnreachedBlocksStillHaveSpansAndMarks) {
    TypeTable types;
    Graph graph = with_an_unreached_block(types);
    graph.blocks[2].span = kEmpty;
    graph.callees.push_back({.kind = CalleeKind::open, .owner = {}, .name = "go"});
    graph.blocks[2].instructions.push_back(
        {.data =
             CallInstr{.callee = {.index = static_cast<std::uint32_t>(graph.callees.size() - 1)},
                       .arguments = {}},
         .span = flow_fixture::kSpan});
    EXPECT_EQ(problems(graph, types, VerifyMode::resolved), (Found{"spans b2", "resolved b2"}));
}

TEST(FlowVerify, ProblemsComeInBlockThenInstructionOrder) {
    TypeTable types;
    Draft draft;
    const LocalId x = marked_local(draft, "x");
    const TempId value = draft.add_temp(types.of(TypeKind::boolean), false);
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    draft.end(b0, Jump{.target = b1});
    draft.emit(b1, Begin{.item = x});
    draft.emit(b1, Const{.result = value, .value = true});
    draft.emit(b1, Const{.result = value, .value = true});
    draft.end(b1, ReturnTerminator{});
    Graph graph = draft.take();
    graph.blocks[b0.index].terminator_span = kEmpty;
    graph.blocks[b1.index].instructions.front().span = kEmpty;
    EXPECT_EQ(problems(graph, types),
              (Found{"spans b0", "spans b1", "definitions b1", "scopes b1"}));
}

// The rule, the place and the message of each problem, such as "scopes b1: the ...".
[[nodiscard]] Found reports(const Graph& graph, const TypeTable& types, VerifyMode mode) {
    Found found;
    for (const Problem& problem : verify(graph, types, mode)) {
        found.push_back(std::format("{} {}: {}", rule_word(problem.rule),
                                    problem.block ? std::format("b{}", problem.block->index)
                                                  : std::string{"graph"},
                                    problem.message));
    }
    return found;
}

// Every kind of fault of rule 1, several in one instruction. The graph has empty spans, a temporary
// that nothing defines and a loop with an item that never ends too, which are not judged.
TEST(FlowVerify, FaultsOfTheStructureComeAloneAndInOrder) {
    const TypeTable types = one_type();
    Draft draft;
    const LocalId x = draft.add_local(LocalKind::binding, "x", {.index = 98});
    const TempId value = draft.add_temp({.index = 99}, true);
    draft.graph().locals[x.index].span = kEmpty;
    draft.graph().parameters = {x, {.index = 5}};
    draft.graph().result = LocalId{.index = 6};
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    draft.emit(b0, Begin{.item = LocalId{.index = 7}});
    draft.emit(b0, EndScope{.item = TempId{.index = 7}});
    draft.emit(b0, CallInstr{.result = TempId{.index = 8},
                             .callee = {.index = 9},
                             .arguments = {{.value = {.index = 9}, .mode = ArgumentMode::take},
                                           {.value = value, .mode = ArgumentMode::take}},
                             .origin = 2});
    draft.emit(b0, Read{.result = value,
                        .access = Access::transfer_open,
                        .place = inside(LocalId{.index = 7},
                                        {{.kind = ProjectionKind::element, .name = {}}})});
    draft.emit(b0, Store{.place = inside(x, {{.kind = ProjectionKind::element, .name = {}}}),
                         .value = {.index = 10}});
    draft.emit(b0, Aggregate{.result = {.index = 11},
                             .kind = AggregateKind::open_case,
                             .open_name = 4,
                             .parts = {}});
    draft.emit(b1, Begin{.item = value});
    draft.end(b1, CaseTest{.subject = 5, .on_match = {.index = 9}, .on_other = b1});
    const Graph graph = draft.take();
    const Found expected{"structure graph: type 98 is not in the table",
                         "structure graph: type 99 is not in the table",
                         "structure graph: local 5 is not a local",
                         "structure graph: local 6 is not a local",
                         "structure b0: local 7 is not a local",
                         "structure b0: %8 is not a temporary",
                         "structure b0: the origin is not an argument",
                         "structure b0: there is no callee 9",
                         "structure b0: %9 is not a temporary",
                         "structure b0: %10 is not a temporary",
                         "structure b0: an element has no index",
                         "structure b0: local 7 is not a local",
                         "structure b0: an element has no index",
                         "structure b0: %11 is not a temporary",
                         "structure b0: there is no open name 4",
                         "structure b0: %12 is not a temporary",
                         "structure b0: the block has no terminator",
                         "structure b1: there is no case subject 5",
                         "structure b1: there is no block 9"};
    EXPECT_EQ(reports(graph, types, VerifyMode::built), expected);
    EXPECT_EQ(reports(graph, types, VerifyMode::resolved), expected);
}

// A graph that breaks each of rules 2 to 6 in the graph itself, in one instruction and in one
// terminator. held is begun and defined in b0 and consumed there. late is defined in b2 alone, one
// way out of b1, and x begins there.
[[nodiscard]] Graph with_faults_of_every_other_rule(TypeTable& types) {
    const TypeRef file = types.of(TypeKind::file);
    const TypeRef boolean = types.of(TypeKind::boolean);
    const TypeRef open = types.of(TypeKind::handed_off);
    Draft draft;
    const LocalId x = marked_local(draft, "x", file);
    const LocalId y = draft.add_local(LocalKind::binding, "y", open);
    const TempId held = draft.add_temp(file, true);
    const TempId flag = draft.add_temp(boolean, false);
    const TempId unused = draft.add_temp(open, false);
    const TempId late = draft.add_temp(file, true);
    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    const BlockId b3 = draft.add_block();
    const auto call = [&draft](std::vector<nex::analysis::flow::Argument> arguments) {
        return CallInstr{.callee =
                             draft.callee({.kind = CalleeKind::open, .owner = {}, .name = "go"}),
                         .arguments = std::move(arguments)};
    };
    draft.emit(b0, Begin{.item = held});
    draft.emit(b0, define(held));
    draft.emit(b0, Const{.result = flag, .value = true});
    draft.emit(b0, Init{.local = y, .value = held});
    draft.end(b0, Jump{.target = b1});
    // Defined again, of a place that is not open, moved with no test, and an open access.
    draft.emit(
        b1,
        Read{.result = flag, .access = Access::transfer_open, .place = inside(x, {step("some")})});
    // Consumed again, and used beside that; and what is not yet defined.
    draft.emit(b1, call({{.value = held, .mode = ArgumentMode::take},
                         {.value = held, .mode = ArgumentMode::read},
                         {.value = late, .mode = ArgumentMode::take}}));
    draft.emit(b1, EndScope{.item = held});
    draft.end(b1, is_case(draft, inside(late, {{.kind = ProjectionKind::open_field, .name = "v"}}),
                          "ok", b2, b3));
    draft.emit(b2, define(late));
    draft.emit(b2, Begin{.item = x});
    draft.end(b2, Jump{.target = b3});
    draft.end(b3, ReturnTerminator{});
    Graph graph = draft.take();
    graph.locals[y.index].span = kEmpty;
    graph.temps[unused.index].span = kEmpty;
    graph.blocks[b1.index].instructions[0].span = kEmpty;
    graph.blocks[b1.index].instructions[1].span = kEmpty;
    graph.blocks[b1.index].terminator_span = kEmpty;
    graph.blocks[b3.index].span = kEmpty;
    return graph;
}

// A part that no binding takes is cleaned and not moved, so the fault says so (ADR 0056).
TEST(FlowVerify, AnUntestedPartThatNoBindingTakesIsSaidToBeCleaned) {
    Scrutinee made = scrutinee();
    made.draft.emit(made.b0, Unpack{.source = made.source, .parts = {{.path = {step("ok")}}}});
    made.draft.end(made.b0, ReturnTerminator{});
    EXPECT_EQ(reports(made.draft.take(), one_type(), VerifyMode::built),
              Found{"consumption b0: the payload of .ok is cleaned where no test has found it"});
}

// By block and place in it, and in one place by rule. Within a rule, as the rule finds them.
TEST(FlowVerify, FaultsOfEveryOtherRuleInOnePlaceComeInTheOrderOfTheRules) {
    TypeTable types;
    const Graph graph = with_faults_of_every_other_rule(types);
    const Found expected{
        "definitions graph: no instruction defines %3",
        "spans graph: local 1 has an empty span",
        "spans graph: %3 has an empty span",
        "resolved graph: the type of local 1 is open",
        "resolved graph: the type of %3 is open",
        // The read.
        "definitions b1: %2 is defined again",
        "scopes b1: local 0 is used while it is not open",
        "consumption b1: the payload of .some is moved where no test has found it",
        "spans b1: the instruction has an empty span",
        "resolved b1: an access is open",
        // The call.
        "definitions b1: %4 is used where it may not be defined",
        "scopes b1: %4 is used while it is not open",
        "consumption b1: %1 is consumed again",
        "consumption b1: %1 is consumed and used by one instruction",
        "spans b1: the instruction has an empty span",
        "resolved b1: a call is open",
        // The case test.
        "definitions b1: %4 is used where it may not be defined",
        "scopes b1: %4 is used while it is not open",
        "consumption b1: %4 is used where it may be consumed already",
        "spans b1: the terminator has an empty span",
        "resolved b1: a field is open",
        "scopes b2: %4 is used while it is not open",
        "scopes b3: the predecessors arrive with different items open",
        "spans b3: the block has an empty span",
    };
    EXPECT_EQ(reports(graph, types, VerifyMode::resolved), expected);
    Found built = expected;
    std::erase_if(built, [](const std::string& line) { return line.starts_with("resolved"); });
    EXPECT_EQ(reports(graph, types, VerifyMode::built), built);
}

// 100,000 blocks in a chain, each beginning a local inside all before it, and an exit chain that
// ends them. A walk that recurses would leave the stack, and a quadratic one the time limit.
TEST(FlowVerify, LongChainsAreLinear) {
    constexpr std::uint32_t kLength = 100'000;
    TypeTable types;
    const TypeRef boolean = types.of(TypeKind::boolean);
    Draft draft;
    const TempId first = draft.add_temp(boolean, false);
    std::vector<LocalId> locals;
    BlockId block = draft.add_block();
    draft.emit(block, Const{.result = first, .value = true});
    for (std::uint32_t at = 0; at < kLength; ++at) {
        const LocalId local = marked_local(draft, "x", boolean);
        locals.push_back(local);
        const TempId copy = draft.add_temp(boolean, false);
        draft.emit(block, Begin{.item = local});
        draft.emit(block, Read{.result = copy, .access = Access::copy, .place = bare(local)});
        const BlockId next = draft.add_block();
        draft.end(block, Jump{.target = next});
        block = next;
    }
    for (const LocalId local : locals | std::views::reverse) {
        draft.emit(block, EndScope{.item = local});
        const BlockId next = draft.add_block();
        draft.end(block, Jump{.target = next});
        block = next;
    }
    const TempId last = draft.add_temp(boolean, false);
    draft.emit(block, UnaryInstr{.result = last, .op = UnaryOp::logical_not, .operand = first});
    draft.end(block, ReturnTerminator{});
    EXPECT_EQ(problems(draft.take(), types), Found{});
}

// Whether each block is reached from the entry on a path that does not pass removed.
[[nodiscard]] std::vector<bool> reached_without(const Graph& graph,
                                                std::optional<std::uint32_t> removed) {
    std::vector<bool> reached(graph.blocks.size());
    std::vector<std::uint32_t> waiting;
    const auto reach = [&](BlockId block) {
        if (block.index != removed && !reached[block.index]) {
            reached[block.index] = true;
            waiting.push_back(block.index);
        }
    };
    reach(BlockId{.index = 0});
    while (!waiting.empty()) {
        const nex::analysis::flow::Terminator& end = graph.blocks[waiting.back()].terminator;
        waiting.pop_back();
        if (const auto* jump = std::get_if<Jump>(&end)) {
            reach(jump->target);
        } else if (const auto* branch = std::get_if<Branch>(&end)) {
            reach(branch->on_true);
            reach(branch->on_false);
        }
    }
    return reached;
}

// count blocks, each ending in a return, a jump or a branch to blocks picked at random.
[[nodiscard]] Graph random_graph(std::minstd_rand& random, std::uint32_t count) {
    Draft draft;
    for (std::uint32_t at = 0; at < count; ++at) {
        draft.add_block();
    }
    const auto any = [&random, count] {
        return BlockId{.index = static_cast<std::uint32_t>(random() % count)};
    };
    for (std::uint32_t at = 0; at < count; ++at) {
        const auto shape = random() % 8;
        if (shape == 0) {
            draft.end({.index = at}, ReturnTerminator{});
        } else if (shape < 3) {
            draft.end({.index = at}, Jump{.target = any()});
        } else {
            const BlockId on_true = any();
            draft.end({.index = at}, Branch{.on_true = on_true, .on_false = any()});
        }
    }
    return draft.take();
}

// By block b: whether a dominates it, as no path from the entry to b passes by a.
[[nodiscard]] std::vector<std::vector<bool>> dominance(const Graph& graph) {
    const std::vector<bool> reached = reached_without(graph, std::nullopt);
    std::vector<std::vector<bool>> dominates;
    for (std::uint32_t a = 0; a < graph.blocks.size(); ++a) {
        const std::vector<bool> passing = reached_without(graph, a);
        std::vector<bool>& row = dominates.emplace_back(graph.blocks.size());
        for (std::uint32_t b = 0; b < graph.blocks.size(); ++b) {
            row[b] = reached[a] && reached[b] && (a == b || !passing[b]);
        }
    }
    return dominates;
}

// The strict dominator of b that all its other strict dominators dominate.
[[nodiscard]] std::optional<BlockId> nearest_dominator(const std::vector<std::vector<bool>>& over,
                                                       std::uint32_t b) {
    std::optional<BlockId> nearest;
    for (std::uint32_t a = 0; a < over.size(); ++a) {
        if (a != b && over[a][b] && (!nearest || over[nearest->index][a])) {
            nearest = BlockId{.index = a};
        }
    }
    return nearest;
}

// What the tree says of one block and each other.
void expect_block(const Dominators& tree, const std::vector<std::vector<bool>>& over,
                  std::uint32_t b) {
    const BlockId block{.index = b};
    EXPECT_EQ(tree.immediate(block), nearest_dominator(over, b)) << "b" << b;
    for (const BlockId child : tree.children(block)) {
        EXPECT_EQ(tree.immediate(child), block);
    }
    for (std::uint32_t a = 0; a < over.size(); ++a) {
        if (tree.reached(block) && tree.reached({.index = a})) {
            EXPECT_EQ(tree.dominates({.index = a}, block), over[a][b])
                << "b" << a << " over b" << b;
        }
    }
}

// A preorder holds each reached block once, after its parent.
void expect_preorder(const Dominators& tree, const std::vector<bool>& reached) {
    std::vector<bool> seen(reached.size());
    std::size_t children = 0;
    for (const BlockId block : tree.preorder()) {
        EXPECT_FALSE(seen[block.index]);
        seen[block.index] = true;
        const std::optional<BlockId> parent = tree.immediate(block);
        EXPECT_TRUE(!parent || seen[parent->index]);
        children += tree.children(block).size();
    }
    EXPECT_EQ(seen, reached);
    EXPECT_EQ(children + 1, tree.preorder().size());
}

TEST(FlowVerify, TheDominatorTreeAgreesWithTheDefinition) {
    // NOLINTNEXTLINE(bugprone-random-generator-seed): every run has to check the same graphs
    std::minstd_rand random{20261220};
    for (std::uint32_t round = 0; round < 2000; ++round) {
        SCOPED_TRACE(round);
        const Graph graph = random_graph(random, 1 + (round % 12));
        const Dominators tree{graph};
        const std::vector<bool> reached = reached_without(graph, std::nullopt);
        const std::vector<std::vector<bool>> over = dominance(graph);
        for (std::uint32_t b = 0; b < graph.blocks.size(); ++b) {
            ASSERT_EQ(tree.reached({.index = b}), reached[b]) << "b" << b;
            expect_block(tree, over, b);
        }
        expect_preorder(tree, reached);
    }
}

}  // namespace

namespace {

// A list of mentions holds a few in itself; a longer one must keep them all, and a second use of
// the same mentions must show nothing of the first.
TEST(FlowMentions, ALongListKeepsItsOrderAndCanBeUsedAgain) {
    CallInstr call;
    for (std::uint32_t at = 0; at < 9; ++at) {
        call.arguments.push_back({.value = {.index = at}, .mode = ArgumentMode::read});
    }
    nex::analysis::flow::detail::Mentions mentions =
        nex::analysis::flow::detail::mentions_of({.data = call});
    ASSERT_EQ(mentions.read.size(), 9U);
    std::uint32_t expected = 0;
    for (const TempId temp : mentions.read) {
        EXPECT_EQ(temp.index, expected++);
    }

    nex::analysis::flow::detail::mentions_into(
        {.data = UnaryInstr{.result = {.index = 3}, .op = UnaryOp{}, .operand = {.index = 7}}},
        mentions);
    ASSERT_EQ(mentions.read.size(), 1U);
    EXPECT_EQ(mentions.read.begin()->index, 7U);
    EXPECT_EQ(mentions.locals.size(), 0U);
}

}  // namespace
