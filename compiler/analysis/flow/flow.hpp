// What is read off a control-flow graph (slice 7 spec, The graph and Ownership of temporaries). It
// is here once, so that the printer and every later analysis agree on it. The IDs of the graph, and
// the targets of its terminators, must exist.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace nex::analysis::flow {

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
// By block: whether it is reached from the entry. Iterative.
[[nodiscard]] std::vector<bool> reachable(const Graph& graph);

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

}  // namespace nex::analysis::flow
