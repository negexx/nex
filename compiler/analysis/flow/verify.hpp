#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"

#include <algorithm>
#include <cstddef>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace nex::analysis::flow::detail {

// What one instruction or terminator mentions (see mentions.hpp).
struct Named {
    std::optional<TempId> defined;
    std::span<const TempId> read;
    std::span<const LocalId> locals;
};

// The mentions of a whole graph, by block: each instruction, then the terminator. Those of all
// entries lie in one list of each kind, so that an entry allocates nothing of its own.
class Names {
public:
    Names(const Graph& graph, std::pmr::memory_resource* memory)
        : first_{memory}, entries_{memory}, reads_{memory}, locals_{memory} {
        std::size_t size = 0;
        first_.reserve(graph.blocks.size() + 1);
        for (const Block& block : graph.blocks) {
            first_.push_back(size);
            size += block.instructions.size() + 1;
        }
        first_.push_back(size);
        entries_.reserve(size);
        // Most entries read two temporaries at most and name one local at most.
        reads_.reserve(2 * size);
        locals_.reserve(size);
        Mentions scratch;
        for (const Block& block : graph.blocks) {
            for (const Instruction& instruction : block.instructions) {
                mentions_into(instruction, scratch);
                add(scratch);
            }
            mentions_into(graph, block.terminator, scratch);
            add(scratch);
        }
    }

    // The number of the entry of a block's first instruction; one past the last block, of all.
    [[nodiscard]] std::size_t first(std::size_t block) const noexcept { return first_[block]; }

    [[nodiscard]] std::size_t blocks() const noexcept { return first_.size() - 1; }

    [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

    [[nodiscard]] Named operator[](std::size_t entry) const noexcept {
        const Entry& of = entries_[entry];
        const std::size_t read = entry == 0 ? 0 : entries_[entry - 1].read_end;
        const std::size_t local = entry == 0 ? 0 : entries_[entry - 1].local_end;
        return {.defined = of.defined,
                .read = std::span{reads_}.subspan(read, of.read_end - read),
                .locals = std::span{locals_}.subspan(local, of.local_end - local)};
    }

private:
    struct Entry {
        std::optional<TempId> defined;
        std::size_t read_end{};
        std::size_t local_end{};
    };

    void add(const Mentions& mentions) {
        reads_.append_range(mentions.read);
        locals_.append_range(mentions.locals);
        entries_.push_back(
            {.defined = mentions.defined, .read_end = reads_.size(), .local_end = locals_.size()});
    }

    std::pmr::vector<std::size_t> first_;  // by BlockId, and one past the last
    std::pmr::vector<Entry> entries_;
    std::pmr::vector<TempId> reads_;
    std::pmr::vector<LocalId> locals_;
};

// Where a problem is: a block, and in it 0 for the block itself, i + 1 for instruction i and one
// more than the last of those for the terminator.
struct Position {
    BlockId block{};
    std::size_t at{};
};

class Findings {
public:
    void add(Rule rule, Position where, std::string message) {
        found_.push_back(
            {.at = where.at,
             .problem = {.rule = rule, .block = where.block, .message = std::move(message)}});
    }

    // A problem of the graph, with no block.
    void add(Rule rule, std::string message) {
        found_.push_back({.problem = {.rule = rule, .message = std::move(message)}});
    }

    [[nodiscard]] bool empty() const noexcept { return found_.empty(); }

    // In block order then instruction order, those of the graph first.
    [[nodiscard]] std::vector<Problem> sorted() && {
        std::ranges::stable_sort(found_, {}, [](const Found& found) {
            return std::pair{found.problem.block, found.at};
        });
        std::vector<Problem> problems;
        problems.reserve(found_.size());
        for (Found& found : found_) {
            problems.push_back(std::move(found.problem));
        }
        return problems;
    }

private:
    struct Found {
        std::size_t at{};
        Problem problem{};
    };

    std::vector<Found> found_;
};

[[nodiscard]] std::string temp_text(TempId temp);

[[nodiscard]] std::string local_text(LocalId local);

void check_structure(const Graph& graph, const TypeTable& types, const Names& names,
                     Findings& findings);

void check_definitions(const Graph& graph, const Names& names, const Dominators& tree,
                       Findings& findings, std::pmr::memory_resource* memory);

void check_scopes(const Graph& graph, const Names& names, Findings& findings,
                  std::pmr::memory_resource* memory);

void check_consumption(const Graph& graph, const Names& names, const Dominators& tree,
                       Findings& findings, std::pmr::memory_resource* memory);

void check_payloads(const Graph& graph, const Dominators& tree, Findings& findings);

void check_spans(const Graph& graph, Findings& findings);

void check_resolved(const Graph& graph, const TypeTable& types, Findings& findings);

}  // namespace nex::analysis::flow::detail
