// The text of a control-flow graph (slice 7 spec, Printing), asserted byte for byte on graphs that
// are written by hand over the names of a resolved package.
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "flow_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"
#include "names_fixture.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using flow_fixture::Draft;
using names_fixture::check;
using names_fixture::check_one;
using names_fixture::Checked;
using nex::BinaryOp;
using nex::Span;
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
using nex::analysis::flow::CheckIndex;
using nex::analysis::flow::CheckRange;
using nex::analysis::flow::Const;
using nex::analysis::flow::Convert;
using nex::analysis::flow::DefaultValue;
using nex::analysis::flow::DependencyKind;
using nex::analysis::flow::EndScope;
using nex::analysis::flow::FailTest;
using nex::analysis::flow::Graph;
using nex::analysis::flow::GraphKind;
using nex::analysis::flow::GraphSet;
using nex::analysis::flow::Init;
using nex::analysis::flow::Jump;
using nex::analysis::flow::Len;
using nex::analysis::flow::LocalId;
using nex::analysis::flow::LocalKind;
using nex::analysis::flow::Place;
using nex::analysis::flow::print;
using nex::analysis::flow::PrintOptions;
using nex::analysis::flow::Projection;
using nex::analysis::flow::ProjectionKind;
using nex::analysis::flow::Read;
using nex::analysis::flow::ReturnTerminator;
using nex::analysis::flow::Static;
using nex::analysis::flow::Store;
using nex::analysis::flow::Subview;
using nex::analysis::flow::TempId;
using nex::analysis::flow::UnaryInstr;
using nex::analysis::flow::Unpack;
using nex::analysis::flow::Unreachable;
using nex::analysis::flow::Wrap;
using nex::names::Resolution;
using nex::names::SymbolId;
using nex::names::SymbolKind;

constexpr PrintOptions kBare{.spans = false, .work = false};

// The declarations whose names the graphs spell.
constexpr std::string_view kProgram{"struct Point {\n"
                                    "    x: u8 = 7\n"
                                    "    y: u8\n"
                                    "}\n"
                                    "enum E { bad, worse(u8) }\n"
                                    "struct Counter {\n"
                                    "    n: u8\n"
                                    "    edit fn bump() {}\n"
                                    "}\n"
                                    "const LIMIT: u8 = 9\n"
                                    "fn f() {\n"
                                    "    const HERE: u8 = 3\n"
                                    "}\n"};

// The symbol of that kind and name; where parent is given, the one whose parent has that name.
[[nodiscard]] SymbolId named(const Resolution& resolution, SymbolKind kind, std::string_view name,
                             std::string_view parent = {}) {
    for (std::uint32_t index = 0; index < resolution.symbols.size(); ++index) {
        const nex::names::Symbol& symbol = resolution.symbols[index];
        const bool owned_by =
            parent.empty() ||
            (symbol.parent && resolution.symbols[symbol.parent->index].name == parent);
        if (symbol.kind == kind && symbol.name == name && owned_by) {
            return SymbolId{.index = index};
        }
    }
    ADD_FAILURE() << "no symbol " << name;
    return SymbolId{};
}

// The span of the first place where text stands in the module at that index.
[[nodiscard]] Span span_of(const Checked& checked, std::string_view text, std::size_t module = 0) {
    const nex::FileId file = checked.package.modules[module].tree.file();
    const std::size_t at = checked.map.text(file).value_or(std::string_view{}).find(text);
    if (at == std::string_view::npos) {
        ADD_FAILURE() << "no " << text;
        return Span{};
    }
    return Span{.file = file,
                .begin = static_cast<std::uint32_t>(at),
                .end = static_cast<std::uint32_t>(at + text.size())};
}

[[nodiscard]] Place place(LocalId root, std::vector<Projection> projections = {}) {
    return Place{.root = root, .projections = std::move(projections)};
}

[[nodiscard]] Place place(TempId root, std::vector<Projection> projections = {}) {
    return Place{.root = root, .projections = std::move(projections)};
}

[[nodiscard]] Projection payload(const Resolution& resolution, std::string_view name,
                                 std::string_view type, std::uint32_t position = 0) {
    return Projection{.kind = ProjectionKind::payload,
                      .symbol = named(resolution, SymbolKind::enum_case, name, type),
                      .name = name,
                      .position = position};
}

// A return that ends a block of its own, so that the graph has no <none>.
[[nodiscard]] BlockId returning(Draft& draft) {
    const BlockId block = draft.add_block();
    draft.end(block, ReturnTerminator{});
    return block;
}

TEST(FlowPrint, EverySpellingOfTheTable) {
    const Checked checked = check_one(std::string{kProgram});
    ASSERT_TRUE(checked.resolution.diagnostics.empty());
    const Resolution& resolution = checked.resolution;
    TypeTable types;
    const auto list_of = [&types](std::initializer_list<TypeRef> items) {
        return types.list(std::vector<TypeRef>{items});
    };
    const TypeRef u8 = types.of(TypeKind::u8);
    const TypeRef usize = types.of(TypeKind::usize);
    const TypeRef boolean = types.of(TypeKind::boolean);
    const TypeRef buffer = types.intern(
        {.kind = TypeKind::vec, .arguments = list_of({u8}), .length = {}, .symbol = {}});
    const TypeRef view = types.intern(
        {.kind = TypeKind::view, .arguments = list_of({u8}), .length = {}, .symbol = {}});
    const TypeRef view_mut = types.intern(
        {.kind = TypeKind::view_mut, .arguments = list_of({u8}), .length = {}, .symbol = {}});
    const auto nominal = [&types, &resolution](TypeKind kind, SymbolKind symbol_kind,
                                               std::string_view name) {
        return types.intern({.kind = kind,
                             .arguments = {},
                             .length = {},
                             .symbol = named(resolution, symbol_kind, name)});
    };
    const TypeRef point = nominal(TypeKind::structure, SymbolKind::struct_type, "Point");
    const TypeRef counter = nominal(TypeKind::structure, SymbolKind::struct_type, "Counter");
    const TypeRef e = nominal(TypeKind::enumeration, SymbolKind::enum_type, "E");
    const TypeRef outcome = types.intern(
        {.kind = TypeKind::result, .arguments = list_of({u8, e}), .length = {}, .symbol = {}});
    const TypeRef open = types.of(TypeKind::handed_off);

    Draft draft;
    draft.graph().kind = GraphKind::function;
    draft.graph().symbol = named(resolution, SymbolKind::function, "f");

    const LocalId a = draft.add_local(LocalKind::parameter, "a", u8);
    const LocalId b = draft.add_local(LocalKind::parameter, "b", u8);
    const LocalId c = draft.add_local(LocalKind::parameter, "c", u8);
    const LocalId d = draft.add_local(LocalKind::parameter, "d", buffer);
    const LocalId self = draft.add_local(LocalKind::self, "self", counter);
    const LocalId x = draft.add_local(LocalKind::binding, "x", u8);
    static_cast<void>(draft.add_local(LocalKind::join, "", u8));
    static_cast<void>(draft.add_local(LocalKind::counter, "", usize));
    const LocalId ret = draft.add_local(LocalKind::result, "", outcome);
    draft.graph().locals[a.index].mode = nex::AccessMode::implicit_read;
    draft.graph().locals[b.index].mode = nex::AccessMode::read;
    draft.graph().locals[c.index].mode = nex::AccessMode::edit;
    draft.graph().locals[d.index].mode = nex::AccessMode::take;
    draft.graph().locals[self.index].mode = nex::AccessMode::edit;

    const BlockId b0 = draft.add_block();
    const BlockId b1 = draft.add_block();
    const BlockId b2 = draft.add_block();
    const BlockId b3 = draft.add_block();
    const BlockId b4 = draft.add_block();
    const BlockId b5 = returning(draft);
    const BlockId b6 = draft.add_block();
    static_cast<void>(draft.add_block());  // b7: no terminator and no way in
    const BlockId c1 = draft.add_chain_block();

    const auto temp = [&draft](TypeRef type) { return draft.add_temp(type, false); };
    const auto read = [&](TypeRef type, Access access, Place from) {
        const TempId result = temp(type);
        draft.emit(b0, Read{.result = result, .access = access, .place = std::move(from)});
        return result;
    };
    const TempId t1 = read(u8, Access::copy, place(a));
    const TempId t2 = read(buffer, Access::move, place(d));
    const TempId t3 = read(u8, Access::transfer_open, place(x));
    const TempId t4 = read(u8, Access::borrow_read, place(x));
    const TempId t5 = read(buffer, Access::borrow_edit, place(d));
    static_cast<void>(read(view, Access::view_read, place(d)));
    static_cast<void>(read(view_mut, Access::view_edit, place(d)));
    const TempId t8 = read(u8, Access::access_open, place(x));
    const TempId t9 =
        read(u8, Access::copy,
             place(self, {{.kind = ProjectionKind::field,
                           .symbol = named(resolution, SymbolKind::field, "n", "Counter"),
                           .name = "n"}}));
    static_cast<void>(
        read(open, Access::copy, place(t5, {{.kind = ProjectionKind::open_field, .name = "v"}})));
    const TempId t11 = read(u8, Access::copy,
                            place(d, {{.kind = ProjectionKind::element, .name = {}, .index = t1}}));
    static_cast<void>(read(u8, Access::copy, place(ret, {payload(resolution, "ok", "Result")})));
    const TempId t13 = read(e, Access::copy, place(ret, {payload(resolution, "err", "Result")}));
    static_cast<void>(read(u8, Access::copy, place(t5, {payload(resolution, "some", "Option")})));
    static_cast<void>(read(u8, Access::copy, place(x, {payload(resolution, "worse", "E")})));

    const auto constant = [&](TypeRef type, decltype(Const::value) value) {
        const TempId result = temp(type);
        draft.emit(b0, Const{.result = result, .value = value});
        return result;
    };
    static_cast<void>(constant(u8, span_of(checked, "7")));
    static_cast<void>(constant(u8, named(resolution, SymbolKind::constant, "LIMIT")));
    static_cast<void>(constant(u8, named(resolution, SymbolKind::local, "HERE")));
    const TempId t19 = constant(boolean, true);

    const TempId t20 = temp(view);
    draft.emit(b0, Static{.result = t20, .elements = 3});
    const TempId t21 = temp(u8);
    draft.emit(b0, UnaryInstr{.result = t21, .op = UnaryOp::negate, .operand = t1});
    const TempId t22 = temp(boolean);
    draft.emit(b0, UnaryInstr{.result = t22, .op = UnaryOp::logical_not, .operand = t19});

    using enum BinaryOp;
    constexpr std::array kBinary{multiply,  divide, remainder,  add,     subtract,     equal,
                                 not_equal, less,   less_equal, greater, greater_equal};
    TempId same;
    for (const BinaryOp op : kBinary) {
        const bool compares = op >= equal;
        const TempId result = temp(compares ? boolean : u8);
        draft.emit(b0, BinaryInstr{.result = result, .op = op, .lhs = t1, .rhs = t9});
        if (op == equal) {
            same = result;
        }
    }

    const TempId t34 = temp(usize);
    draft.emit(b0, Convert{.result = t34, .operand = t1});
    const TempId t35 = temp(usize);
    draft.emit(b0, Len{.result = t35, .base = t5});
    draft.emit(b0, CheckIndex{.index = t34, .length = t35});
    draft.emit(b0, CheckRange{.lower = t34, .upper = t35, .length = t35});
    const TempId t36 = temp(view);
    draft.emit(b0, Subview{.result = t36, .base = t5, .lower = t34, .upper = t35});

    const TempId t37 = temp(u8);
    draft.emit(b0, CallInstr{.result = t37,
                             .callee = draft.callee(
                                 {.kind = CalleeKind::function,
                                  .symbol = named(resolution, SymbolKind::function, "f"),
                                  .owner = {},
                                  .name = {}}),
                             .arguments = {{.value = t1, .mode = ArgumentMode::read},
                                           {.value = t2, .mode = ArgumentMode::take}}});
    draft.emit(b0, CallInstr{.callee = draft.callee(
                                 {.kind = CalleeKind::method,
                                  .symbol = named(resolution, SymbolKind::method, "bump"),
                                  .owner = {},
                                  .name = {}}),
                             .arguments = {{.value = t5, .mode = ArgumentMode::read}},
                             .receiver = true});
    draft.emit(b0,
               CallInstr{.callee = draft.callee(
                             {.kind = CalleeKind::builtin_function, .owner = {}, .name = "print"}),
                         .arguments = {{.value = t4, .mode = ArgumentMode::read}}});
    draft.emit(b0,
               CallInstr{.callee = draft.callee(
                             {.kind = CalleeKind::builtin_member, .owner = "Vec", .name = "clear"}),
                         .arguments = {{.value = t5, .mode = ArgumentMode::read}},
                         .receiver = true});
    draft.emit(
        b0, CallInstr{.callee = draft.callee(
                          {.kind = CalleeKind::builtin_member, .owner = "expect", .name = "equal"}),
                      .arguments = {{.value = t1, .mode = ArgumentMode::read},
                                    {.value = t1, .mode = ArgumentMode::read}}});
    draft.emit(b0, CallInstr{.callee = draft.callee(
                                 {.kind = CalleeKind::open, .owner = {}, .name = "grow"}),
                             .arguments = {{.value = t8, .mode = ArgumentMode::open}}});

    const auto aggregate = [&](TypeRef type, Aggregate made) {
        made.result = temp(type);
        const TempId result = made.result;
        draft.emit(b0, std::move(made));
        return result;
    };
    const TempId t38 =
        aggregate(point, {.kind = AggregateKind::structure,
                          .symbol = named(resolution, SymbolKind::struct_type, "Point"),
                          .parts = {{.value = t1, .name = "x"}, {.value = t9, .name = "y"}}});
    static_cast<void>(aggregate(buffer, {.kind = AggregateKind::array,
                                         .parts = {{.value = t1, .name = {}},
                                                   {.value = t20, .spread = true, .name = {}}}}));
    const auto case_of = [&](std::string_view name, std::string_view type,
                             std::vector<nex::analysis::flow::Part> parts) {
        return Aggregate{.kind = AggregateKind::enum_case,
                         .symbol = named(resolution, SymbolKind::enum_case, name, type),
                         .parts = std::move(parts)};
    };
    static_cast<void>(aggregate(outcome, case_of("some", "Option", {{.value = t1, .name = {}}})));
    static_cast<void>(aggregate(e, case_of("worse", "E", {{.value = t1, .name = {}}})));
    static_cast<void>(aggregate(outcome, case_of("none", "Option", {})));
    static_cast<void>(aggregate(open, {.kind = AggregateKind::open_case,
                                       .open_name = draft.open_name("name"),
                                       .parts = {{.value = t1, .name = {}}}}));

    const TempId t44 = temp(u8);
    draft.emit(b0, DefaultValue{.result = t44,
                                .field = named(resolution, SymbolKind::field, "x", "Point")});
    draft.emit(b0, Init{.local = x, .value = t1});
    draft.emit(b0, Init{.local = ret, .value = t1, .wrap = Wrap::ok});
    draft.emit(b0, Init{.local = ret, .wrap = Wrap::ok});
    draft.emit(b0, Init{.local = ret, .value = t13, .wrap = Wrap::err});
    draft.emit(
        b0, Store{.place = place(d, {{.kind = ProjectionKind::element, .name = {}, .index = t1}}),
                  .value = t11});
    draft.emit(b0, FailTest{.error = t13});
    draft.emit(b0, Begin{.item = x});
    draft.emit(b0, Begin{.item = t38});
    draft.emit(b0, EndScope{.item = t38});
    draft.emit(b0, EndScope{.item = x});

    draft.end(b0, Branch{.condition = same, .on_true = b1, .on_false = b2});
    draft.end(b1, Branch{.condition = t19, .on_true = b3, .on_false = b4});
    // A test is by name: of a built-in case, which has no symbol, or of a user case.
    draft.end(b2, draft.case_test({.place = place(t3), .name = "ok"}, b3, b4));
    draft.end(b3, draft.case_test({.place = place(t5),
                                   .symbol = named(resolution, SymbolKind::enum_case, "worse", "E"),
                                   .name = "worse"},
                                  b4, b5));
    draft.end(b4, Jump{.target = c1});
    draft.end(b6, Unreachable{});
    draft.end(c1, Jump{.target = b6});

    draft.graph().work = {.nodes = 12, .blocks = 9, .instructions = 60, .temporaries = 44};
    draft.graph().dependencies = {
        {.kind = DependencyKind::function, .symbol = named(resolution, SymbolKind::function, "f")},
        {.kind = DependencyKind::function, .symbol = named(resolution, SymbolKind::method, "bump")},
        {.kind = DependencyKind::field_default,
         .symbol = named(resolution, SymbolKind::field, "x", "Point")},
        {.kind = DependencyKind::constant,
         .symbol = named(resolution, SymbolKind::constant, "LIMIT")}};

    constexpr std::string_view kExpected{
        "fn main.f\n"
        "  param a: u8\n"
        "  param read b: u8\n"
        "  param edit c: u8\n"
        "  param take d: Vec<u8>\n"
        "  param edit self: Counter\n"
        "  local x: u8\n"
        "  local $1: u8\n"
        "  local $2: usize\n"
        "  local $ret: Result<u8, E>\n"
        "b0:\n"
        "  %1: u8 = copy a\n"
        "  %2: Vec<u8> = move d\n"
        "  %3: u8 = transfer? x\n"
        "  %4: u8 = borrow read x\n"
        "  %5: Vec<u8> = borrow edit d\n"
        "  %6: View<u8> = view read d\n"
        "  %7: ViewMut<u8> = view edit d\n"
        "  %8: u8 = access? x\n"
        "  %9: u8 = copy self.n\n"
        "  %10: ? = copy %5.v?\n"
        "  %11: u8 = copy d[%1]\n"
        "  %12: u8 = copy $ret.ok\n"
        "  %13: E = copy $ret.err\n"
        "  %14: u8 = copy %5.some\n"
        "  %15: u8 = copy x.worse.0\n"
        "  %16: u8 = const 7\n"
        "  %17: u8 = const main.LIMIT\n"
        "  %18: u8 = const HERE\n"
        "  %19: bool = const true\n"
        "  %20: View<u8> = static [3]\n"
        "  %21: u8 = neg %1\n"
        "  %22: bool = not %19\n"
        "  %23: u8 = mul %1, %9\n"
        "  %24: u8 = div %1, %9\n"
        "  %25: u8 = rem %1, %9\n"
        "  %26: u8 = add %1, %9\n"
        "  %27: u8 = sub %1, %9\n"
        "  %28: bool = eq %1, %9\n"
        "  %29: bool = ne %1, %9\n"
        "  %30: bool = lt %1, %9\n"
        "  %31: bool = le %1, %9\n"
        "  %32: bool = gt %1, %9\n"
        "  %33: bool = ge %1, %9\n"
        "  %34: usize = convert %1\n"
        "  %35: usize = len %5\n"
        "  check-index %34, %35\n"
        "  check-range %34, %35, %35\n"
        "  %36: View<u8> = subview %5[%34..%35]\n"
        "  %37: u8 = call main.f(%1, take %2)\n"
        "  call main.Counter.bump(%5)\n"
        "  call print(%4)\n"
        "  call Vec.clear(%5)\n"
        "  call expect.equal(%1, %1)\n"
        "  call? grow(%8)\n"
        "  %38: Point = aggregate main.Point { x: %1, y: %9 }\n"
        "  %39: Vec<u8> = aggregate [%1, ..%20]\n"
        "  %40: Result<u8, E> = aggregate .some(%1)\n"
        "  %41: E = aggregate main.E.worse(%1)\n"
        "  %42: Result<u8, E> = aggregate .none\n"
        "  %43: ? = aggregate case? .name(%1)\n"
        "  %44: u8 = default main.Point.x\n"
        "  init x = %1\n"
        "  init $ret = .ok(%1)\n"
        "  init $ret = .ok\n"
        "  init $ret = .err(%13)\n"
        "  store d[%1] = %11\n"
        "  fail-test %13\n"
        "  begin x\n"
        "  begin %38\n"
        "  end-scope %38\n"
        "  end-scope x\n"
        "  branch %28 -> b1 [%1 == %9], b2 [%1 != %9]\n"
        "b1:\n"
        "  branch %19 -> b3, b4\n"
        "b2:\n"
        "  case %3 .ok -> b3, b4\n"
        "b3:\n"
        "  case %5 .worse -> b4, b5\n"
        "b4:\n"
        "  jump c1\n"
        "b5:\n"
        "  return\n"
        "b6:\n"
        "  unreachable\n"
        "b7: (unreached)\n"
        "  <none>\n"
        "c1:\n"
        "  jump b6\n"
        "work: nodes 12, blocks 9, instructions 60, temporaries 44\n"
        "uses: fn main.f, fn main.Counter.bump, default main.Point.x, const main.LIMIT\n"};

    const Graph graph = draft.take();
    EXPECT_EQ(print(graph, checked.map, resolution, types, {.spans = false, .work = true}),
              kExpected);
}

// A branch names what each edge implies, for each comparison.
TEST(FlowPrint, FactsOfEachComparisonFollowTheirEdges) {
    const Checked checked = check_one("fn f() {}\n");
    TypeTable types;
    Draft draft;
    draft.graph().symbol = named(checked.resolution, SymbolKind::function, "f");
    const TempId lhs = draft.add_temp(types.of(TypeKind::u8), false);
    const TempId rhs = draft.add_temp(types.of(TypeKind::u8), false);
    using enum BinaryOp;
    constexpr std::array kComparisons{equal, not_equal, less, less_equal, greater, greater_equal};
    std::vector<BlockId> heads;
    heads.reserve(kComparisons.size());
    for (std::size_t at = 0; at < kComparisons.size(); ++at) {
        heads.push_back(draft.add_block());
    }
    const BlockId done = returning(draft);
    for (std::size_t at = 0; at < kComparisons.size(); ++at) {
        const TempId condition = draft.add_temp(types.of(TypeKind::boolean), false);
        draft.emit(
            heads[at],
            BinaryInstr{.result = condition, .op = kComparisons.at(at), .lhs = lhs, .rhs = rhs});
        const BlockId next = at + 1 < heads.size() ? heads[at + 1] : done;
        draft.end(heads[at], Branch{.condition = condition, .on_true = next, .on_false = done});
    }
    const std::string text = print(draft.take(), checked.map, checked.resolution, types, kBare);
    for (const std::string_view line : {"  branch %3 -> b1 [%1 == %2], b6 [%1 != %2]\n",
                                        "  branch %4 -> b2 [%1 != %2], b6 [%1 == %2]\n",
                                        "  branch %5 -> b3 [%1 < %2], b6 [%1 >= %2]\n",
                                        "  branch %6 -> b4 [%1 <= %2], b6 [%1 > %2]\n",
                                        "  branch %7 -> b5 [%1 > %2], b6 [%1 <= %2]\n",
                                        "  branch %8 -> b6 [%1 >= %2], b6 [%1 < %2]\n"}) {
        EXPECT_TRUE(text.contains(line)) << line << text;
    }
}

// The names of the graph line, and a set of graphs with a blank line between two.
TEST(FlowPrint, GraphLinesNameWhatTheyAreOf) {
    const Checked checked = check_one("struct Point { x: u8 = 7 }\n"
                                      "struct Box { n: u8 }\n"
                                      "interface Show { fn show() }\n"
                                      "impl Show for Box {\n"
                                      "    fn show() {}\n"
                                      "}\n"
                                      "fn f() {}\n"
                                      "test \"adds\" {}\n");
    ASSERT_TRUE(checked.resolution.diagnostics.empty());
    const Resolution& resolution = checked.resolution;
    const TypeTable types;
    const auto graph_of = [](Graph graph) {
        Draft draft;
        draft.graph() = std::move(graph);
        static_cast<void>(returning(draft));
        return draft.take();
    };
    GraphSet set;
    set.graphs.push_back(graph_of({.kind = GraphKind::function,
                                   .site = {},
                                   .symbol = named(resolution, SymbolKind::function, "f"),
                                   .name = {},
                                   .parameters = {},
                                   .locals = {},
                                   .temps = {},
                                   .blocks = {},
                                   .dependencies = {}}));
    set.graphs.push_back(graph_of({.kind = GraphKind::function,
                                   .site = {},
                                   .symbol = named(resolution, SymbolKind::method, "show", "Box"),
                                   .name = {},
                                   .parameters = {},
                                   .locals = {},
                                   .temps = {},
                                   .blocks = {},
                                   .dependencies = {}}));
    set.graphs.push_back(graph_of({.kind = GraphKind::test,
                                   .site = {},
                                   .name = "\"adds\"",
                                   .parameters = {},
                                   .locals = {},
                                   .temps = {},
                                   .blocks = {},
                                   .dependencies = {}}));
    set.graphs.push_back(graph_of({.kind = GraphKind::field_default,
                                   .site = {},
                                   .symbol = named(resolution, SymbolKind::field, "x", "Point"),
                                   .name = {},
                                   .parameters = {},
                                   .locals = {},
                                   .temps = {},
                                   .blocks = {},
                                   .dependencies = {}}));
    EXPECT_EQ(print(set, checked.map, resolution, types, kBare), "fn main.f\n"
                                                                 "b0:\n"
                                                                 "  return\n"
                                                                 "\n"
                                                                 "fn main.Box.show\n"
                                                                 "b0:\n"
                                                                 "  return\n"
                                                                 "\n"
                                                                 "test \"adds\"\n"
                                                                 "b0:\n"
                                                                 "  return\n"
                                                                 "\n"
                                                                 "default main.Point.x\n"
                                                                 "b0:\n"
                                                                 "  return\n");
    EXPECT_EQ(print(GraphSet{}, checked.map, resolution, types), "");
}

TEST(FlowPrint, NoWorkAndNoDependencies) {
    const Checked checked = check_one("fn f() {}\n");
    const TypeTable types;
    Draft draft;
    draft.graph().symbol = named(checked.resolution, SymbolKind::function, "f");
    static_cast<void>(returning(draft));
    EXPECT_EQ(
        print(draft.take(), checked.map, checked.resolution, types, {.spans = false, .work = true}),
        "fn main.f\n"
        "b0:\n"
        "  return\n"
        "work: nodes 0, blocks 0, instructions 0, temporaries 0\n"
        "uses: none\n");
}

TEST(FlowPrint, SpansAreLineAndColumn) {
    const Checked checked = check({{.path = "main",
                                    .text = "fn main() {\n"
                                            "    let x = 1\n"
                                            "}\n"},
                                   {.path = "other", .text = "const N: u8 = 2\n"}});
    ASSERT_TRUE(checked.resolution.diagnostics.empty());
    TypeTable types;
    Draft draft;
    draft.graph().symbol = named(checked.resolution, SymbolKind::function, "main");
    draft.graph().span = span_of(checked, "fn main() {\n    let x = 1\n}");
    const TempId one = draft.add_temp(types.of(TypeKind::u8), false);
    const TempId two = draft.add_temp(types.of(TypeKind::u8), false);
    const LocalId x = draft.add_local(LocalKind::binding, "x", types.of(TypeKind::u8));
    draft.graph().locals[x.index].span = span_of(checked, "x = 1");
    const BlockId entry = draft.add_block();
    draft.emit(entry, Const{.result = one, .value = span_of(checked, "1")});
    draft.graph().blocks[entry.index].instructions.back().span = span_of(checked, "1");
    // A span of another file than that of the graph has its path.
    draft.emit(entry,
               Const{.result = two, .value = named(checked.resolution, SymbolKind::constant, "N")});
    draft.graph().blocks[entry.index].instructions.back().span = span_of(checked, "2", 1);
    draft.end(entry, ReturnTerminator{});
    draft.graph().blocks[entry.index].terminator_span = span_of(checked, "}");
    EXPECT_EQ(
        print(draft.take(), checked.map, checked.resolution, types, {.spans = true, .work = false}),
        "fn main.main @1:1\n"
        "  local x: u8 @2:9\n"
        "b0:\n"
        "  %1: u8 = const 1 @2:13\n"
        "  %2: u8 = const other.N @src/other.nex:1:15\n"
        "  return @3:1\n");
}

// A block with no terminator has no span to show.
TEST(FlowPrint, AMissingTerminatorHasNoSpan) {
    const Checked checked = check_one("fn f() {}\n");
    const TypeTable types;
    Draft draft;
    draft.graph().symbol = named(checked.resolution, SymbolKind::function, "f");
    draft.graph().span = span_of(checked, "fn f() {}");
    static_cast<void>(draft.add_block());
    EXPECT_EQ(
        print(draft.take(), checked.map, checked.resolution, types, {.spans = true, .work = false}),
        "fn main.f @1:1\n"
        "b0:\n"
        "  <none>\n");
}

TEST(FlowPrint, DuplicateNamesAndHiddenLocals) {
    const Checked checked = check_one("fn f() {}\n");
    TypeTable types;
    const TypeRef u8 = types.of(TypeKind::u8);
    Draft draft;
    draft.graph().symbol = named(checked.resolution, SymbolKind::function, "f");
    static_cast<void>(draft.add_local(LocalKind::parameter, "x", u8));
    const LocalId join = draft.add_local(LocalKind::join, "", u8);
    const LocalId second = draft.add_local(LocalKind::binding, "x", u8);
    static_cast<void>(draft.add_local(LocalKind::counter, "", u8));
    const LocalId third = draft.add_local(LocalKind::binding, "x", u8);
    const TempId value = draft.add_temp(u8, false);
    const BlockId entry = draft.add_block();
    draft.emit(entry, Read{.result = value, .access = Access::copy, .place = place(second)});
    draft.emit(entry, Init{.local = join, .value = value});
    draft.emit(entry, EndScope{.item = third});
    draft.end(entry, ReturnTerminator{});
    EXPECT_EQ(print(draft.take(), checked.map, checked.resolution, types, kBare),
              "fn main.f\n"
              "  param x: u8\n"
              "  local $1: u8\n"
              "  local x#2: u8\n"
              "  local $2: u8\n"
              "  local x#3: u8\n"
              "b0:\n"
              "  %1: u8 = copy x#2\n"
              "  init $1 = %1\n"
              "  end-scope x#3\n"
              "  return\n");
}

TEST(FlowPrint, UnreachedBlocksAreMarked) {
    const Checked checked = check_one("fn f() {}\n");
    const TypeTable types;
    Draft draft;
    draft.graph().symbol = named(checked.resolution, SymbolKind::function, "f");
    const BlockId entry = draft.add_block();
    const BlockId skipped = draft.add_block();
    const BlockId last = returning(draft);
    const BlockId chain = draft.add_chain_block();
    draft.end(entry, Jump{.target = last});
    draft.end(skipped, Jump{.target = chain});
    draft.end(chain, Jump{.target = last});
    EXPECT_EQ(print(draft.take(), checked.map, checked.resolution, types, kBare),
              "fn main.f\n"
              "b0:\n"
              "  jump b2\n"
              "b1: (unreached)\n"
              "  jump c1\n"
              "b2:\n"
              "  return\n"
              "c1: (unreached)\n"
              "  jump b2\n");
}

TEST(FlowPrint, ChainBlocksComeLast) {
    const Checked checked = check_one("fn f() {}\n");
    const TypeTable types;
    Draft draft;
    draft.graph().symbol = named(checked.resolution, SymbolKind::function, "f");
    const BlockId entry = draft.add_block();
    const BlockId first = draft.add_chain_block();
    const BlockId middle = draft.add_block();
    const BlockId second = draft.add_chain_block();
    draft.end(entry, Jump{.target = middle});
    draft.end(middle, Jump{.target = second});
    draft.end(second, Jump{.target = first});
    draft.end(first, ReturnTerminator{});
    EXPECT_EQ(print(draft.take(), checked.map, checked.resolution, types, kBare), "fn main.f\n"
                                                                                  "b0:\n"
                                                                                  "  jump b1\n"
                                                                                  "b1:\n"
                                                                                  "  jump c2\n"
                                                                                  "c1:\n"
                                                                                  "  return\n"
                                                                                  "c2:\n"
                                                                                  "  jump c1\n");
}

TEST(FlowPrint, OpenTypesPrintAQuestionMark) {
    const Checked checked = check_one("fn f() {}\n");
    TypeTable types;
    const TypeRef open = types.of(TypeKind::handed_off);
    const TypeRef nested = types.intern({.kind = TypeKind::vec,
                                         .arguments = types.list(std::array{open}),
                                         .length = {},
                                         .symbol = {}});
    Draft draft;
    draft.graph().symbol = named(checked.resolution, SymbolKind::function, "f");
    static_cast<void>(draft.add_local(LocalKind::binding, "x", types.of(TypeKind::error)));
    static_cast<void>(draft.add_local(LocalKind::binding, "y", open));
    const TempId value = draft.add_temp(nested, false);
    const BlockId entry = draft.add_block();
    draft.emit(entry, Const{.result = value, .value = false});
    draft.end(entry, ReturnTerminator{});
    EXPECT_EQ(print(draft.take(), checked.map, checked.resolution, types, kBare),
              "fn main.f\n"
              "  local x: ?\n"
              "  local y: ?\n"
              "b0:\n"
              "  %1: ? = const false\n"
              "  return\n");
}

// An aggregate of no parts, and a case test and a payload that the tables leave open.
TEST(FlowPrint, EmptyAggregatesAndOpenCases) {
    const Checked checked = check_one("struct Unit {}\n"
                                      "enum E { bad }\n"
                                      "fn f() {}\n");
    ASSERT_TRUE(checked.resolution.diagnostics.empty());
    const Resolution& resolution = checked.resolution;
    TypeTable types;
    const TypeRef u8 = types.of(TypeKind::u8);
    Draft draft;
    draft.graph().symbol = named(resolution, SymbolKind::function, "f");
    const LocalId x = draft.add_local(LocalKind::binding, "x", u8);
    const BlockId entry = draft.add_block();
    const auto aggregate = [&draft, entry, u8](Aggregate made) {
        made.result = draft.add_temp(u8, false);
        draft.emit(entry, std::move(made));
    };
    aggregate({.kind = AggregateKind::structure,
               .symbol = named(resolution, SymbolKind::struct_type, "Unit"),
               .parts = {}});
    aggregate({.kind = AggregateKind::array, .parts = {}});
    aggregate({.kind = AggregateKind::enum_case,
               .symbol = named(resolution, SymbolKind::enum_case, "bad", "E"),
               .parts = {}});
    aggregate(
        {.kind = AggregateKind::open_case, .open_name = draft.open_name("name"), .parts = {}});
    const auto read = [&draft, entry, u8, x](std::string_view name, std::uint32_t position) {
        const TempId result = draft.add_temp(u8, false);
        draft.emit(
            entry,
            Read{.result = result,
                 .access = Access::copy,
                 .place = place(
                     x, {{.kind = ProjectionKind::payload, .name = name, .position = position}})});
    };
    // With no symbol, only a name that a built-in case has is taken for one.
    read("some", 0);
    read("pair", 1);
    draft.end(entry, ReturnTerminator{});
    EXPECT_EQ(print(draft.take(), checked.map, resolution, types, kBare),
              "fn main.f\n"
              "  local x: u8\n"
              "b0:\n"
              "  %1: u8 = aggregate main.Unit {}\n"
              "  %2: u8 = aggregate []\n"
              "  %3: u8 = aggregate main.E.bad\n"
              "  %4: u8 = aggregate case? .name\n"
              "  %5: u8 = copy x.some\n"
              "  %6: u8 = copy x.pair.1\n"
              "  return\n");
}

// A hand-built graph may lack what its kind needs. That is shown, not read.
TEST(FlowPrint, WhatIsNotThereIsAQuestionMark) {
    const Checked checked = check_one("fn f() {}\n");
    TypeTable types;
    const TypeRef u8 = types.of(TypeKind::u8);
    Draft draft;
    const LocalId x = draft.add_local(LocalKind::binding, "x", u8);
    const TempId value = draft.add_temp(u8, false);
    const BlockId entry = draft.add_block();
    draft.emit(entry, Read{.result = value,
                           .access = Access::copy,
                           .place = place(x, {{.kind = ProjectionKind::element, .name = {}}})});
    draft.emit(entry, CallInstr{.callee = draft.callee(
                                    {.kind = CalleeKind::function, .owner = {}, .name = {}}),
                                .arguments = {}});
    draft.emit(entry, Aggregate{.result = value, .kind = AggregateKind::structure, .parts = {}});
    draft.emit(entry, Aggregate{.result = value,
                                .kind = AggregateKind::enum_case,
                                .open_name = draft.open_name("a"),
                                .parts = {}});
    draft.end(entry, ReturnTerminator{});
    EXPECT_EQ(print(draft.take(), checked.map, checked.resolution, types, kBare),
              "fn ?\n"
              "  local x: u8\n"
              "b0:\n"
              "  %1: u8 = copy x[?]\n"
              "  call ?()\n"
              "  %1: u8 = aggregate ? {}\n"
              "  %1: u8 = aggregate .a\n"
              "  return\n");
}

TEST(FlowPrint, AnUnpackListsWhatItBindsAndCleans) {
    const Checked checked = check_one("fn f() {}\n");
    TypeTable types;
    const TypeRef u8 = types.of(TypeKind::u8);
    Draft draft;
    const LocalId source = draft.add_local(LocalKind::scrutinee, "", u8);
    const LocalId a = draft.add_local(LocalKind::binding, "a", u8);
    const BlockId entry = draft.add_block();
    draft.emit(
        entry,
        Unpack{.source = source,
               .parts = {
                   {.path = {{.kind = ProjectionKind::payload, .name = "some"},
                             {.kind = ProjectionKind::payload, .name = "both"}},
                    .binding = a},
                   {.path = {{.kind = ProjectionKind::payload, .name = "some"},
                             {.kind = ProjectionKind::payload, .name = "both", .position = 1}}}}});
    draft.emit(entry, Unpack{.source = source, .parts = {{.path = {}}}});
    draft.emit(entry, Unpack{.source = source, .parts = {}});
    draft.end(entry, ReturnTerminator{});
    EXPECT_EQ(print(draft.take(), checked.map, checked.resolution, types, kBare),
              "fn ?\n"
              "  local $1: u8\n"
              "  local a: u8\n"
              "b0:\n"
              "  unpack $1: a = $1.some.both.0, clean $1.some.both.1\n"
              "  unpack $1: clean $1\n"
              "  unpack $1\n"
              "  return\n");
}

// A lent binding has its name, and its mode tells it from one that owns its value (ADR 0056).
TEST(FlowPrint, ALentBindingHasItsNameAndItsMode) {
    const Checked checked = check_one("fn f() {}\n");
    TypeTable types;
    const TypeRef u8 = types.of(TypeKind::u8);
    Draft draft;
    static_cast<void>(draft.add_local(LocalKind::binding, "a", u8));
    static_cast<void>(draft.add_local(LocalKind::lent, "a", u8));
    draft.graph().locals.back().mode = nex::AccessMode::read;
    static_cast<void>(draft.add_local(LocalKind::lent, "b", u8));
    draft.graph().locals.back().mode = nex::AccessMode::edit;
    draft.end(draft.add_block(), ReturnTerminator{});
    EXPECT_EQ(print(draft.take(), checked.map, checked.resolution, types, kBare),
              "fn ?\n"
              "  local a: u8\n"
              "  local read a#2: u8\n"
              "  local edit b: u8\n"
              "b0:\n"
              "  return\n");
}

TEST(FlowPrint, TheSameGraphPrintsTheSameBytes) {
    const Checked checked = check_one("fn f() {}\n");
    TypeTable types;
    Draft draft;
    draft.graph().symbol = named(checked.resolution, SymbolKind::function, "f");
    static_cast<void>(draft.add_local(LocalKind::binding, "x", types.of(TypeKind::u8)));
    static_cast<void>(draft.add_local(LocalKind::binding, "x", types.of(TypeKind::u8)));
    static_cast<void>(returning(draft));
    const Graph graph = draft.take();
    EXPECT_EQ(print(graph, checked.map, checked.resolution, types),
              print(graph, checked.map, checked.resolution, types));
}

}  // namespace
