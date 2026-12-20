// Shared by the control-flow graph tests: a graph written by hand, one thing at a time.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace flow_fixture {

// The span of everything in a drafted graph.
inline constexpr nex::Span kSpan{.file = {.index = 0, .revision = 1}, .begin = 1, .end = 2};

// Builds a graph. Each add gives the ID of what it added.
struct Draft {
    nex::analysis::flow::Graph graph{.span = kSpan};

    nex::analysis::flow::TempId add_temp(nex::analysis::TypeRef type, bool owned) {
        graph.temps.push_back({.type = type, .span = kSpan, .owned = owned});
        return {.index = last(graph.temps.size())};
    }

    nex::analysis::flow::LocalId add_local(nex::analysis::flow::LocalKind kind,
                                           std::string_view name,
                                           nex::analysis::TypeRef type = {}) {
        graph.locals.push_back({.kind = kind, .name = name, .type = type, .span = kSpan});
        return {.index = last(graph.locals.size())};
    }

    nex::analysis::flow::BlockId add_block() {
        graph.blocks.push_back({.span = kSpan});
        return {.index = last(graph.blocks.size())};
    }

    // A block of an exit chain.
    nex::analysis::flow::BlockId add_chain_block() {
        const nex::analysis::flow::BlockId block = add_block();
        graph.blocks[block.index].chain = true;
        return block;
    }

    void emit(nex::analysis::flow::BlockId block, nex::analysis::flow::InstructionData data) {
        graph.blocks[block.index].instructions.push_back({.data = std::move(data), .span = kSpan});
    }

    void end(nex::analysis::flow::BlockId block, nex::analysis::flow::Terminator terminator) {
        graph.blocks[block.index].terminator = std::move(terminator);
        graph.blocks[block.index].terminator_span = kSpan;
    }

    // The graph drafted so far. The draft is spent.
    [[nodiscard]] nex::analysis::flow::Graph take() { return std::move(graph); }

private:
    [[nodiscard]] static std::uint32_t last(std::size_t size) noexcept {
        return static_cast<std::uint32_t>(size - 1);
    }
};

}  // namespace flow_fixture
