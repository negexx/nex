// What each instruction and terminator of a graph mentions: the temporary it defines, the
// temporaries it reads and the locals it reads or writes. The verifier and the move checker read
// graphs through it, so that each of them says what an instruction does once.
#pragma once

#include "analysis/flow/graph.hpp"

#include <optional>
#include <vector>

namespace nex::analysis::flow::detail {

// A marker (Begin, EndScope) names nothing here, as it is no use.
struct Mentions {
    std::optional<TempId> defined = std::nullopt;
    std::vector<TempId> read;
    std::vector<LocalId> locals;  // read or written
};

[[nodiscard]] Mentions mentions_of(const Instruction& instruction);
[[nodiscard]] Mentions mentions_of(const Terminator& terminator);

// By block: each instruction, then the terminator.
[[nodiscard]] std::vector<std::vector<Mentions>> mentions_in(const Graph& graph);

}  // namespace nex::analysis::flow::detail
