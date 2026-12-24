// The control-flow graphs of a package, and what is read off one (slice 7 spec, The graph,
// Ownership of temporaries and Verifier), here once, so that every analysis agrees on it. The IDs
// of the graph, and the targets of its terminators, must exist: verify, which checks that they do,
// is the only function that takes a graph before that is known.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace nex::analysis::flow {

// The graphs of every function and method with a body, test block and field default, in module
// path order, then source order, each given to visit as it is lowered: visit owns it, and it need
// not be kept after visit returns. The analysis must be one of this package with no error
// diagnostic. Generic bodies once, not per instance.
void visit_graphs(const SourceMap& map, const names::Package& package,
                  const names::Resolution& resolution, const Analysis& analysis,
                  const std::function<void(Graph)>& visit);
// The same graphs, all kept, in the order that visit_graphs gives them.
[[nodiscard]] GraphSet build_graphs(const SourceMap& map, const names::Package& package,
                                    const names::Resolution& resolution, const Analysis& analysis);

// The two edges of a branch.
enum class Edge : std::uint8_t { on_true, on_false };
enum class Relation : std::uint8_t { equal, not_equal, less, less_equal, greater, greater_equal };

// left relation right.
struct Fact {
    TempId left;
    Relation relation{};
    TempId right;

    friend bool operator==(const Fact&, const Fact&) = default;
};

// What the edge of the branch that ends the block implies: the comparison that defines its
// condition in that block, on integers, negated on the false edge. None for anything else. Linear
// in the block's instructions.
[[nodiscard]] std::optional<Fact> fact_of(const Graph& graph, const TypeTable& types, BlockId block,
                                          Edge edge);
// The temporaries that the instruction consumes, as the table "Ownership of temporaries" says:
// init, store, every non-spread part, take arguments, the value of a $ret write or fail-test, and a
// move or transfer? of a bare temporary. A payload move and an open argument consume none here.
[[nodiscard]] std::vector<TempId> consumed(const Instruction& instruction);
// The same, added to the end of temps, for who asks of many instructions.
void consumed_into(const Instruction& instruction, std::vector<TempId>& temps);
// By block: whether it is reached from the entry. Iterative.
[[nodiscard]] std::vector<bool> reachable(const Graph& graph);
// Whether the type is not known and is written "?": it is an error, or it has a part that is
// handed_off or an open array length, at any depth.
[[nodiscard]] bool is_open_type(const TypeTable& types, TypeRef type) noexcept;

// built: a graph as the lowering leaves it. resolved: one with no open mark left.
enum class VerifyMode : std::uint8_t { built, resolved };
// The rules of the spec's Verifier section, numbered as there.
enum class Rule : std::uint8_t { structure = 1, definitions, scopes, consumption, spans, resolved };

struct Problem {
    Rule rule{Rule::structure};
    std::optional<BlockId> block =
        std::nullopt;  // none for a problem of the graph, such as no entry
    std::string message;

    friend bool operator==(const Problem&, const Problem&) = default;
};

// Every problem, in block order then instruction order. Where the graph breaks rule 1, only the
// problems of that rule: the others read the graph through its IDs. Linear in the graph up to a
// logarithm.
[[nodiscard]] std::vector<Problem> verify(const Graph& graph, const TypeTable& types,
                                          VerifyMode mode);

struct PrintOptions {
    bool spans{true};  // " @line:column" after each local, instruction and terminator
    bool work{true};   // the work: and uses: lines
};

// The graph as text for people, not a stable format. The same input gives the same bytes. The map,
// the resolution and the types must be those that the graph was made from.
[[nodiscard]] std::string print(const Graph& graph, const SourceMap& map,
                                const names::Resolution& resolution, const TypeTable& types,
                                PrintOptions options = {});
// The graphs in order, separated by one blank line.
[[nodiscard]] std::string print(const GraphSet& graphs, const SourceMap& map,
                                const names::Resolution& resolution, const TypeTable& types,
                                PrintOptions options = {});

// The first problem of the graph in resolved mode, as emit_cfg names it: "<graph line>: rule <n> in
// <block>: <message>", or nothing when the graph verifies.
[[nodiscard]] std::optional<std::string> fault_of(const Graph& graph, const SourceMap& map,
                                                  const names::Resolution& resolution,
                                                  const TypeTable& types);

// What nex check --emit=cfg prints: verifies every graph in resolved mode and prints them, or names
// the first problem, as "<graph line>: rule <n> in <block>: <message>", with the block as it is
// printed and with no block for a problem of the graph. A problem is a fault of the lowering.
[[nodiscard]] std::expected<std::string, std::string> emit_cfg(const GraphSet& graphs,
                                                               const SourceMap& map,
                                                               const names::Resolution& resolution,
                                                               const TypeTable& types);

}  // namespace nex::analysis::flow
