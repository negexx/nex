// The six rules of the spec's Verifier section. Rule 1 comes first and alone: the others read the
// graph through its IDs and targets.
#include "analysis/flow/verify.hpp"

#include "analysis/analysis.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"

#include <array>
#include <cstddef>
#include <format>
#include <memory_resource>
#include <string>
#include <utility>
#include <vector>

namespace nex::analysis::flow {

namespace detail {

[[nodiscard]] std::string temp_text(TempId temp) { return std::format("%{}", temp.index + 1); }

[[nodiscard]] std::string local_text(LocalId local) { return std::format("local {}", local.index); }

}  // namespace detail

namespace {

// The bytes that the lists of one graph may take from the stack before they take from the heap.
constexpr std::size_t kScratchBytes = 4096;
// The most blocks of a graph that keeps its lists until all of it is checked.
constexpr std::size_t kSmallGraphBlocks = 256;

using detail::check_consumption;
using detail::check_definitions;
using detail::check_payloads;
using detail::check_resolved;
using detail::check_scopes;
using detail::check_spans;
using detail::check_structure;
using detail::Dominators;
using detail::Findings;
using detail::Names;

}  // namespace

std::vector<Problem> verify(const Graph& graph, const TypeTable& types, VerifyMode mode) {
    Findings findings;
    // The lists that the rules make for a small graph come from the stack, so that it allocates
    // little. That memory is given back only at the end, so a large graph takes its lists from the
    // heap, where what one rule is done with is free for the next.
    std::array<std::byte, kScratchBytes> buffer{};
    std::pmr::monotonic_buffer_resource scratch{buffer.data(), buffer.size()};
    std::pmr::memory_resource* const memory =
        graph.blocks.size() <= kSmallGraphBlocks ? &scratch : std::pmr::new_delete_resource();
    const Names names{graph, memory};
    check_structure(graph, types, names, findings);
    if (!findings.empty()) {
        return std::move(findings).sorted();
    }
    const Dominators tree{graph};
    check_definitions(graph, names, tree, findings, memory);
    check_scopes(graph, names, findings, memory);
    check_consumption(graph, names, tree, findings, memory);
    check_payloads(graph, tree, findings);
    check_spans(graph, findings);
    if (mode == VerifyMode::resolved) {
        check_resolved(graph, types, findings);
    }
    return std::move(findings).sorted();
}

}  // namespace nex::analysis::flow
