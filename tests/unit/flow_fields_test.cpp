// What a graph says and its printed form leaves out: marks, modes, origins, symbols, spans and the
// order of its lists. The expected values are written from the source by hand. The last tests are
// of storage that the lowering keeps from body to body: a body after another has the graph that it
// has alone, in every field.
#include "analysis/flow/graph.hpp"
#include "flow_fixture.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace flow = nex::analysis::flow;
using flow_fixture::graph_of;
using flow_fixture::Lowered;
using Lines = std::vector<std::string>;

[[nodiscard]] Lowered lowered_main(std::string text) {
    return flow_fixture::lowered({{.path = "main", .text = std::move(text)}});
}

[[nodiscard]] std::string_view source(const Lowered& made, nex::Span span) {
    const std::string_view text = made.typed.checked.map.text(span.file).value();
    return text.substr(span.begin, span.end - span.begin);
}

// "S.a" for a field, method or case, "f" for what has no type; "-" for none.
[[nodiscard]] std::string symbol_text(const Lowered& made,
                                      std::optional<nex::names::SymbolId> symbol) {
    if (!symbol) {
        return "-";
    }
    const nex::names::Resolution& resolution = made.typed.checked.resolution;
    const nex::names::Symbol& named = nex::names::symbol(resolution, *symbol);
    if (!named.parent) {
        return named.name;
    }
    return std::format("{}.{}", nex::names::symbol(resolution, *named.parent).name, named.name);
}

// What visit adds for each instruction, in the order of the blocks.
template <class Visit> [[nodiscard]] Lines each_instruction(const flow::Graph& graph, Visit visit) {
    Lines lines;
    for (const flow::Block& block : graph.blocks) {
        for (const flow::Instruction& instruction : block.instructions) {
            visit(instruction, lines);
        }
    }
    return lines;
}

[[nodiscard]] constexpr std::string_view kind_word(flow::LocalKind kind) noexcept {
    using enum flow::LocalKind;
    switch (kind) {
        case parameter:
            return "parameter";
        case self:
            return "self";
        case binding:
            return "binding";
        case join:
            return "join";
        case counter:
            return "counter";
        case scrutinee:
            return "scrutinee";
        case result:
            return "result";
    }
    std::unreachable();
}

[[nodiscard]] constexpr std::string_view mode_word(std::optional<nex::AccessMode> mode) noexcept {
    if (!mode) {
        return "";
    }
    using enum nex::AccessMode;
    switch (*mode) {
        case implicit_read:
            return " implicit";
        case read:
            return " read";
        case edit:
            return " edit";
        case take:
            return " take";
    }
    std::unreachable();
}

// The kind, name, mode and marks of each local.
[[nodiscard]] Lines locals_of(const flow::Graph& graph) {
    Lines lines;
    for (const flow::Local& local : graph.locals) {
        lines.push_back(std::format("{}{}{}{}{}{}", kind_word(local.kind),
                                    local.name.empty() ? "" : " ", local.name,
                                    mode_word(local.mode), local.marked ? " marked" : "",
                                    local.reassignable ? " var" : ""));
    }
    return lines;
}

// The source, kind and ownership of each temporary.
[[nodiscard]] Lines temps_of(const Lowered& made, const flow::Graph& graph) {
    Lines lines;
    for (const flow::Temp& temp : graph.temps) {
        std::string_view kind;
        switch (temp.kind) {
            case flow::TempKind::value:
                kind = "value";
                break;
            case flow::TempKind::loan:
                kind = "loan";
                break;
            case flow::TempKind::static_view:
                kind = "static";
                break;
        }
        lines.push_back(
            std::format("{}: {}{}", source(made, temp.span), kind, temp.owned ? " owned" : ""));
    }
    return lines;
}

// The root and the steps of a place, each step with its symbol and position.
[[nodiscard]] std::string place_text(const Lowered& made, const flow::Place& place) {
    const auto* local = std::get_if<flow::LocalId>(&place.root);
    std::string text = local != nullptr
                           ? std::format("local {}", local->index)
                           : std::format("temp {}", std::get<flow::TempId>(place.root).index);
    for (const flow::Projection& step : place.projections) {
        using enum flow::ProjectionKind;
        switch (step.kind) {
            case field:
                text += std::format(", field {}", symbol_text(made, step.symbol));
                break;
            case open_field:
                text += std::format(", open field {}", step.name);
                break;
            case element:
                text += std::format(", element {}",
                                    step.index ? std::to_string(step.index->index) : "-");
                break;
            case payload:
                text += std::format(", payload {} {} {}", step.name, symbol_text(made, step.symbol),
                                    step.position);
                break;
        }
    }
    return text;
}

// The place of each read, and whether a pattern made it.
[[nodiscard]] Lines reads_of(const Lowered& made, const flow::Graph& graph) {
    return each_instruction(graph, [&made](const flow::Instruction& instruction, Lines& lines) {
        if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
            lines.push_back(place_text(made, read->place) + (read->pattern ? ", pattern" : ""));
        }
    });
}

[[nodiscard]] constexpr std::string_view argument_word(flow::ArgumentMode mode) noexcept {
    using enum flow::ArgumentMode;
    switch (mode) {
        case take:
            return "take";
        case read:
            return "read";
        case edit:
            return "edit";
        case open:
            return "open";
    }
    std::unreachable();
}

// The callee of each call by its place in Graph::callees, the receiver, the mode of each argument
// and the origin of the result.
[[nodiscard]] Lines calls_of(const Lowered& made, const flow::Graph& graph) {
    return each_instruction(graph, [&](const flow::Instruction& instruction, Lines& lines) {
        const auto* call = std::get_if<flow::CallInstr>(&instruction.data);
        if (call == nullptr) {
            return;
        }
        const flow::Callee& callee = graph.callees[call->callee.index];
        std::string line =
            std::format("{} {}{}:", call->callee.index,
                        callee.symbol ? symbol_text(made, callee.symbol) : std::string{callee.name},
                        call->receiver ? " on" : "");
        for (const flow::Argument& argument : call->arguments) {
            line += std::format(" {}", argument_word(argument.mode));
        }
        if (call->origin) {
            line += std::format(" from {}", *call->origin);
        }
        lines.push_back(std::move(line));
    });
}

// The name, field and spread of each part of each aggregate, one line for an aggregate.
[[nodiscard]] Lines parts_of(const Lowered& made, const flow::Graph& graph) {
    return each_instruction(graph, [&made](const flow::Instruction& instruction, Lines& lines) {
        const auto* aggregate = std::get_if<flow::Aggregate>(&instruction.data);
        if (aggregate == nullptr) {
            return;
        }
        std::string line = std::format("{}:", symbol_text(made, aggregate->symbol));
        for (const flow::Part& part : aggregate->parts) {
            line += std::format(" ({}={}{})", part.name, symbol_text(made, part.field),
                                part.spread ? " spread" : "");
        }
        lines.push_back(std::move(line));
    });
}

// Where the value of each constant is from, which the text of a value does not tell.
[[nodiscard]] Lines constants_of(const Lowered& made, const flow::Graph& graph) {
    return each_instruction(graph, [&made](const flow::Instruction& instruction, Lines& lines) {
        const auto* constant = std::get_if<flow::Const>(&instruction.data);
        if (constant == nullptr) {
            return;
        }
        if (const auto* literal = std::get_if<nex::Span>(&constant->value)) {
            lines.push_back(std::format("literal {}", source(made, *literal)));
        } else if (const auto* symbol = std::get_if<nex::names::SymbolId>(&constant->value)) {
            lines.push_back(std::format("symbol {}", symbol_text(made, *symbol)));
        } else if (const auto* truth = std::get_if<bool>(&constant->value)) {
            lines.push_back(std::format("made {}", *truth));
        } else {
            lines.push_back(std::format("made {}", std::get<std::uint64_t>(constant->value)));
        }
    });
}

// The place of each tested case in Graph::case_subjects, and what is asked there.
[[nodiscard]] Lines tests_of(const Lowered& made, const flow::Graph& graph) {
    Lines lines;
    for (const flow::Block& block : graph.blocks) {
        if (const auto* test = std::get_if<flow::CaseTest>(&block.terminator)) {
            const flow::CaseSubject& asked = graph.case_subjects[test->subject];
            lines.push_back(std::format("{} {} {}: {}", test->subject, asked.name,
                                        symbol_text(made, asked.symbol),
                                        place_text(made, asked.place)));
        }
    }
    return lines;
}

// The source of each block and whether it is of an exit chain, in the order of Graph::blocks.
[[nodiscard]] Lines blocks_of(const Lowered& made, const flow::Graph& graph) {
    Lines lines;
    for (const flow::Block& block : graph.blocks) {
        lines.push_back(std::format("{}{}", block.chain ? "chain " : "", source(made, block.span)));
    }
    return lines;
}

[[nodiscard]] Lines dependencies_of(const Lowered& made, const flow::Graph& graph) {
    Lines lines;
    std::ranges::transform(graph.dependencies, std::back_inserter(lines),
                           [&made](const flow::Dependency& dependency) {
                               return symbol_text(made, dependency.symbol);
                           });
    return lines;
}

// What the site of the graph is called in the syntax.
[[nodiscard]] std::string_view site_name(const Lowered& made, const flow::Graph& graph) {
    const nex::SyntaxTree& tree = made.typed.checked.package.modules[graph.module.index].tree;
    if (const auto* fn = std::get_if<nex::FnId>(&graph.site)) {
        return source(made, tree.span(tree.fn(*fn).signature.name));
    }
    if (const auto* test = std::get_if<nex::DeclId>(&graph.site)) {
        return source(made, tree.span(std::get<nex::TestDecl>(tree.decl(*test).data).name));
    }
    const nex::MemberId field = std::get<nex::MemberId>(graph.site);
    return source(made, tree.span(std::get<nex::Field>(tree.member(field).data).name));
}

// The module, symbol, site, parameters and result of a graph.
[[nodiscard]] std::string identity_of(const Lowered& made, const flow::Graph& graph) {
    std::string text =
        std::format("{} {} {}:", made.typed.checked.package.modules[graph.module.index].path,
                    symbol_text(made, graph.symbol), site_name(made, graph));
    for (const flow::LocalId parameter : graph.parameters) {
        text += std::format(" {}", parameter.index);
    }
    if (graph.result) {
        text += std::format(" -> {}", graph.result->index);
    }
    return text;
}

// ----- Each field -----

// What has markers: every binding, and what is held for a statement. A parameter has them only
// where it is taken, and a counter and the result never do.
TEST(FlowFields, ALocalSaysWhatItIsAndWhetherItHasMarkers) {
    const Lowered made =
        lowered_main("fn make() -> Option<Buffer<u8>> => make()\n"
                     "struct Counter {\n"
                     "    n: u8\n"
                     "    fn get() -> u8 => n\n"
                     "    take fn drain(a: Buffer<u8>, read b: Buffer<u8>, edit c: Buffer<u8>,\n"
                     "                  take d: Buffer<u8>, o: Option<u8>) -> u8 {\n"
                     "        let x: u8 = 1\n"
                     "        var y: u8 = 2\n"
                     "        for i in 0..x {}\n"
                     "        let z = x == y && y == x\n"
                     "        match make() {\n"
                     "            .some(v) => {},\n"
                     "            .none => {},\n"
                     "        }\n"
                     "        return match o {\n"
                     "            .some(w) => w,\n"
                     "            .none => y,\n"
                     "        }\n"
                     "    }\n"
                     "}\n");
    const flow::Graph* get = graph_of(made, "Counter.get");
    const flow::Graph* drain = graph_of(made, "Counter.drain");
    ASSERT_NE(get, nullptr);
    ASSERT_NE(drain, nullptr);
    EXPECT_EQ(locals_of(*get), (Lines{"self self implicit", "result"}));
    EXPECT_EQ(locals_of(*drain),
              (Lines{"self self take marked", "parameter a implicit", "parameter b read",
                     "parameter c edit", "parameter d take marked", "parameter o implicit",
                     "result", "binding x marked", "binding y marked var", "counter",
                     "binding i marked", "binding z marked", "join marked", "scrutinee marked",
                     "binding v marked", "join marked", "binding w marked"}));
}

// A value that may not be Copy is owned, and a loan never is, whatever its type. The span is of the
// expression, without parentheses around it.
TEST(FlowFields, ATemporarySaysWhetherItIsALoanAndWhetherItIsOwned) {
    const Lowered made = lowered_main("fn make() -> Buffer<u8> => make()\n"
                                      "fn keep(take b: Buffer<u8>) {}\n"
                                      "fn peek(b: Buffer<u8>) {}\n"
                                      "fn fill(edit b: Buffer<u8>) {}\n"
                                      "fn see(v: View<u8>) {}\n"
                                      "fn f(take a: Buffer<u8>, edit e: Buffer<u8>, n: u8) {\n"
                                      "    _ = (n) + 1\n"
                                      "    keep(make())\n"
                                      "    peek((a))\n"
                                      "    fill(e)\n"
                                      "    see(a)\n"
                                      "    see([7, 8])\n"
                                      "    let b = a\n"
                                      "}\n");
    const flow::Graph* graph = graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    EXPECT_EQ(temps_of(made, *graph),
              (Lines{"n: value", "1: value", "(n) + 1: value", "make(): value owned", "a: loan",
                     "e: loan", "a: loan", "[7, 8]: static", "a: value owned"}));
}

// The read that begins a binding of a pattern, and no other.
TEST(FlowFields, AReadSaysWhetherAPatternMadeIt) {
    const Lowered made = lowered_main("fn show(n: u8) {}\n"
                                      "fn f(o: Option<u8>) {\n"
                                      "    match o {\n"
                                      "        .some(x) => show(x),\n"
                                      "        .none => {},\n"
                                      "    }\n"
                                      "}\n");
    const flow::Graph* graph = graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    EXPECT_EQ(reads_of(made, *graph),
              (Lines{"local 0", "temp 0, payload some - 0, pattern", "local 1"}));
}

// The callees are listed in the order of the calls, the inner calls before the outer one.
TEST(FlowFields, ACallSaysHowItTakesWhatItIsGiven) {
    const Lowered made =
        lowered_main("struct Frame {\n"
                     "    b: Buffer<u8>\n"
                     "    fn all() -> View<u8> { return b }\n"
                     "    edit fn put(n: u8, take c: Buffer<u8>) {}\n"
                     "    take fn end() {}\n"
                     "    static fn of(n: u8, v: View<u8>) -> View<u8> { return v }\n"
                     "}\n"
                     "fn mix(a: Buffer<u8>, edit b: Buffer<u8>, take c: Buffer<u8>) {}\n"
                     "fn see(v: View<u8>) {}\n"
                     "fn f(a: Buffer<u8>, edit b: Buffer<u8>, take c: Buffer<u8>,\n"
                     "     take d: Buffer<u8>, take x: Frame) {\n"
                     "    mix(a, b, c)\n"
                     "    x.put(1, d)\n"
                     "    see(Frame.of(1, x.all()))\n"
                     "    x.end()\n"
                     "}\n");
    const flow::Graph* graph = graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    EXPECT_EQ(calls_of(made, *graph),
              (Lines{"0 mix: read edit take", "1 Frame.put on: edit read take",
                     "2 Frame.all on: read from 0", "3 Frame.of: read read from 1", "4 see: read",
                     "5 Frame.end on: take"}));
}

// A case of a program has a symbol in a place and in a test, and a built-in one has a name alone.
TEST(FlowFields, AStepOfAPlaceAndATestedCaseNameTheirSymbols) {
    const Lowered made = lowered_main("enum E { bad }\n"
                                      "enum Pair { two(u8, u8), empty }\n"
                                      "struct In { p: Pair }\n"
                                      "struct Out { n: u8, deep: In }\n"
                                      "fn check() -> u8 throws(E) => 1\n"
                                      "fn f(s: Out, o: Option<u8>) -> u8 throws(E) {\n"
                                      "    _ = s.n\n"
                                      "    let q = check()?\n"
                                      "    match o {\n"
                                      "        .some(z) => {},\n"
                                      "        .none => {},\n"
                                      "    }\n"
                                      "    return match s.deep.p {\n"
                                      "        .two(x, y) => y,\n"
                                      "        .empty => q,\n"
                                      "    }\n"
                                      "}\n");
    const flow::Graph* graph = graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    // By block: the block after the first match stands before the second test of that match.
    EXPECT_EQ(tests_of(made, *graph),
              (Lines{"0 ok -: temp 1", "1 some -: temp 4", "3 two Pair.two: temp 6",
                     "2 none -: temp 4", "4 empty Pair.empty: temp 6"}));
    EXPECT_EQ(reads_of(made, *graph),
              (Lines{"local 0, field Out.n", "temp 1, payload ok - 0", "local 1",
                     "temp 1, payload err - 0", "local 0, field Out.deep, field In.p",
                     "temp 4, payload some - 0, pattern", "local 5",
                     "temp 6, payload two Pair.two 0, pattern",
                     "temp 6, payload two Pair.two 1, pattern", "local 7", "local 3"}));
}

TEST(FlowFields, APartNamesItsField) {
    const Lowered made = lowered_main("struct P { a: u8, b: u8 = 2 }\n"
                                      "enum E { one(u8) }\n"
                                      "fn f(n: u8, xs: [u8; 2]) {\n"
                                      "    _ = P { a: n }\n"
                                      "    _ = [n, ..xs]\n"
                                      "    _ = E.one(n)\n"
                                      "}\n");
    const flow::Graph* graph = graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    EXPECT_EQ(parts_of(made, *graph),
              (Lines{"P: (a=P.a) (b=P.b)", "-: (=-) (=- spread)", "E.one: (=-)"}));
}

// The values of a && that is used and of the step of a loop are of no literal.
TEST(FlowFields, AConstantSaysWhereItsValueIsFrom) {
    const Lowered made = lowered_main("const k: bool = true\n"
                                      "fn f(c: bool) {\n"
                                      "    _ = true\n"
                                      "    _ = k\n"
                                      "    let x = c && false\n"
                                      "    for _ in 0..1 {}\n"
                                      "}\n");
    const flow::Graph* graph = graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    EXPECT_EQ(constants_of(made, *graph),
              (Lines{"literal true", "symbol k", "made true", "made false", "literal 0",
                     "literal 1", "literal false", "made 1"}));
}

// The array literal itself, not the parentheses around it.
TEST(FlowFields, AStaticViewNamesItsLiteral) {
    const Lowered made = lowered_main("fn see(v: View<u8>) {}\n"
                                      "fn f() {\n"
                                      "    see([1])\n"
                                      "    see(([2, 3]))\n"
                                      "}\n");
    const flow::Graph* graph = graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    const nex::SyntaxTree& tree = made.typed.checked.package.modules[graph->module.index].tree;
    const Lines literals =
        each_instruction(*graph, [&](const flow::Instruction& instruction, Lines& lines) {
            if (const auto* view = std::get_if<flow::Static>(&instruction.data)) {
                lines.emplace_back(source(made, tree.span(tree.expr(view->literal).span)));
            }
        });
    EXPECT_EQ(literals, (Lines{"[1]", "[2, 3]"}));
}

// Exit chains stand among the blocks of the body, where the first exit that needs them made them.
TEST(FlowFields, BlocksAreInTheOrderTheyWereMade) {
    const Lowered made = lowered_main("fn f(c: bool) {\n"
                                      "    let x: u8 = 1\n"
                                      "    if c { return }\n"
                                      "    if c {}\n"
                                      "}\n");
    const flow::Graph* graph = graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    EXPECT_EQ(blocks_of(made, *graph),
              (Lines{"{\n    let x: u8 = 1\n    if c { return }\n    if c {}\n}", "{ return }",
                     "if c { return }", "chain return", "chain return", "{}", "if c {}"}));
}

// In the order of the source, the modules by path.
TEST(FlowFields, AGraphNamesItsDeclaration) {
    const Lowered made = flow_fixture::lowered({{.path = "b",
                                                 .text = "struct S {\n"
                                                         "    a: u8 = 1\n"
                                                         "    edit fn bump(n: u8) -> u8 => n\n"
                                                         "}\n"
                                                         "test \"one\" {}\n"},
                                                {.path = "a", .text = "fn f(x: u8, y: u8) {}\n"}});
    Lines identities;
    for (const flow::Graph& graph : made.graphs.graphs) {
        identities.push_back(identity_of(made, graph));
    }
    EXPECT_EQ(identities,
              (Lines{"a f f: 0 1", "b S.a a: -> 0", "b S.bump bump: 0 1 -> 2", "b - \"one\":"}));
}

// ----- One body after another -----

// Everything that the graph says, with lines and columns for places in the source.
[[nodiscard]] std::string described(const Lowered& made, const flow::Graph& graph) {
    std::string text = flow_fixture::text_of(made, graph, {});
    text += identity_of(made, graph);
    text += '\n';
    for (const Lines& lines :
         {locals_of(graph), temps_of(made, graph), reads_of(made, graph), calls_of(made, graph),
          parts_of(made, graph), constants_of(made, graph), tests_of(made, graph),
          blocks_of(made, graph), dependencies_of(made, graph)}) {
        for (const std::string& line : lines) {
            text += line;
            text += '\n';
        }
        text += "--\n";
    }
    return text;
}

constexpr std::string_view kShared{"enum E { bad }\n"
                                   "enum K { a(Buffer<u8>), b }\n"
                                   "struct P { x: u8, y: u8 = limit }\n"
                                   "const limit: u8 = 3\n"
                                   "fn load() -> Buffer<u8> throws(E) => load()?\n"
                                   "fn held(b: Buffer<u8>) -> bool => true\n"
                                   "fn see(v: View<u8>) {}\n"};

// Declarations of one graph each. The names in them are the same, and so is what they use. N stands
// for what tells two of them apart.
constexpr std::array<std::string_view, 9> kBodies{
    // A match, whose arms bind and give a value.
    "fn N(c: bool, take a: Buffer<u8>, take k: K) -> Buffer<u8> {\n"
    "    let x = match k {\n"
    "        .a(b) => b,\n"
    "        .b => a,\n"
    "    }\n"
    "    see(x)\n"
    "    return x\n"
    "}\n",
    // A && for its value and one that is branched on.
    "fn N(c: bool, take a: Buffer<u8>, take k: K) {\n"
    "    let x = c && held(a) && limit == 3\n"
    "    if x || held(a) {\n"
    "        let b = a\n"
    "    }\n"
    "}\n",
    // Errors that leave and one that is caught.
    "fn N(c: bool, take a: Buffer<u8>, take k: K) throws(E) {\n"
    "    let x = load()?\n"
    "    let b = load() catch |e| {\n"
    "        throw .bad\n"
    "    }\n"
    "    see((x))\n"
    "}\n",
    // A loop, left from its middle.
    "fn N(c: bool, take a: Buffer<u8>, take k: K) {\n"
    "    for x in 0..limit {\n"
    "        let b = P { x: x }\n"
    "        if c && held(a) {\n"
    "            return\n"
    "        }\n"
    "    }\n"
    "}\n",
    // An expression alone, which throws nothing and leaves nothing open.
    "fn N(c: bool, take a: Buffer<u8>, take k: K) -> Buffer<u8> => a\n",
    // Nothing at all.
    "fn N(c: bool, a: Buffer<u8>, k: K) {}\n",
    // A receiver.
    "struct SN {\n"
    "    x: Buffer<u8>\n"
    "    take fn m(c: bool, take a: Buffer<u8>) throws(E) {\n"
    "        see(x)\n"
    "        return\n"
    "    }\n"
    "}\n",
    // A test, whose ? fails it.
    "test \"N\" {\n"
    "    let x = load()?\n"
    "    let a = P { x: limit, y: 1 }\n"
    "}\n",
    // The default of a field, which leaves by its value.
    "struct DN {\n"
    "    a: P = P { x: limit }\n"
    "}\n",
};

[[nodiscard]] std::string named(std::string_view body, std::string_view name) {
    std::string text{body};
    for (std::size_t at = text.find('N'); at != std::string::npos; at = text.find('N', at)) {
        text.replace(at, 1, name);
        at += name.size();
    }
    return text;
}

// Lines hold the place of the body before, so that spans agree, and what the bodies share comes
// last, so that nothing is lowered ahead of them.
void expect_same_as_alone(std::string_view first, std::string_view second) {
    const std::string before = named(first, "one");
    const std::string after = named(second, "two");
    const std::string lines(static_cast<std::size_t>(std::ranges::count(before, '\n')), '\n');
    const Lowered alone = lowered_main(std::format("{}{}{}", lines, after, kShared));
    const Lowered both = lowered_main(std::format("{}{}{}", before, after, kShared));
    // The graphs of the bodies come first, one for each.
    ASSERT_GE(alone.graphs.graphs.size(), 1U);
    ASSERT_EQ(both.graphs.graphs.size(), alone.graphs.graphs.size() + 1);
    EXPECT_EQ(described(both, both.graphs.graphs[1]), described(alone, alone.graphs.graphs[0]));
}

// The storage of the lowering is of the body in hand: whatever stands before a body, its graph is
// the same as when it is the first of the package.
TEST(FlowFields, ABodyAfterAnotherIsLoweredAsIfItWereAlone) {
    for (const auto [second, body] : std::views::enumerate(kBodies)) {
        for (const auto [first, body_before] : std::views::enumerate(kBodies)) {
            SCOPED_TRACE(std::format("body {} after body {}", second, first));
            expect_same_as_alone(body_before, body);
            if (HasFatalFailure()) {
                return;
            }
        }
    }
}

// What the body before used is used again, and the names are those of the body.
TEST(FlowFields, EachBodyListsWhatItUsesAndBinds) {
    const Lowered made = lowered_main("const k: u8 = 1\n"
                                      "fn g(n: u8) {}\n"
                                      "fn one(a: u8) {\n"
                                      "    let x = a\n"
                                      "    g(k)\n"
                                      "}\n"
                                      "fn two(a: u8) {\n"
                                      "    g(k)\n"
                                      "    let x = a\n"
                                      "}\n");
    for (const std::string_view name : {"one", "two"}) {
        SCOPED_TRACE(name);
        const flow::Graph* graph = graph_of(made, name);
        ASSERT_NE(graph, nullptr);
        EXPECT_EQ(dependencies_of(made, *graph), (Lines{"k", "g"}));
        EXPECT_EQ(locals_of(*graph), (Lines{"parameter a implicit", "binding x marked"}));
    }
}

// Two modules with the same tree but for a type, so that an expression has the same number in both:
// parentheses that become a view in one are a plain loan in the other.
TEST(FlowFields, AConversionStaysInItsModule) {
    constexpr std::string_view kViews{"fn see(v: View<u8>) {}\n"
                                      "fn f(b: Buffer<u8>) { see((b)) }\n"};
    constexpr std::string_view kLoans{"fn see(v: Buffer<u8>) {}\n"
                                      "fn f(b: Buffer<u8>) { see((b)) }\n"};
    const auto accesses = [](std::string_view first, std::string_view second) {
        const Lowered made = flow_fixture::lowered({{.path = "a", .text = std::string{first}},
                                                    {.path = "b", .text = std::string{second}}});
        std::vector<flow::Access> found;
        for (const flow::Graph& graph : made.graphs.graphs) {
            for (const flow::Block& block : graph.blocks) {
                for (const flow::Instruction& instruction : block.instructions) {
                    if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
                        found.push_back(read->access);
                    }
                }
            }
        }
        return found;
    };
    using enum flow::Access;
    EXPECT_EQ(accesses(kViews, kLoans), (std::vector{view_read, borrow_read}));
    EXPECT_EQ(accesses(kLoans, kViews), (std::vector{borrow_read, view_read}));
}

// An expression body whose first arm is the first statement of its module, a block.
constexpr std::string_view kArms{"fn f(o: Option<u8>) => match o {\n"
                                 "    .some(x) => {},\n"
                                 "    .none => {},\n"
                                 "}\n"};

// The body of the module before is a block with the number of that arm.
void expect_arms_as_alone_after(std::string_view before) {
    const Lowered alone = flow_fixture::lowered({{.path = "b", .text = std::string{kArms}}});
    const Lowered both = flow_fixture::lowered(
        {{.path = "a", .text = std::string{before}}, {.path = "b", .text = std::string{kArms}}});
    ASSERT_EQ(alone.graphs.graphs.size(), 1U);
    ASSERT_EQ(both.graphs.graphs.size(), 2U);
    EXPECT_TRUE(std::ranges::all_of(
        both.typed.checked.package.modules, [](const nex::names::ParsedModule& module) {
            return std::holds_alternative<nex::BlockStmt>(module.tree.stmt({.index = 0}).data);
        }));
    EXPECT_EQ(described(both, both.graphs.graphs[1]), described(alone, alone.graphs.graphs[0]));
}

// The end of a block that is a body leaves the body, and that of a block with the same number in
// the next module does not.
TEST(FlowFields, TheEndOfABodyStaysInItsModule) {
    expect_arms_as_alone_after("fn g() {}\n");
    expect_arms_as_alone_after("test \"g\" {}\n");
}

}  // namespace
