#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/verify.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <memory_resource>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {
namespace {

// The stack buffer for the lists of Payloads, which take less than 64 bytes for a block.
constexpr std::size_t kPayloadBytes = 2048;
constexpr std::size_t kSmallPayloadBlocks = kPayloadBytes / 64;

// Whether what is at def has happened wherever use is reached. Both blocks are reached.
[[nodiscard]] bool precedes(const Dominators& tree, Position def, Position use) noexcept {
    return def.block == use.block ? def.at < use.at : tree.dominates(def.block, use.block);
}

// Calls visit with each position of a reached block and what is named there.
template <class Visit>
void for_each_reached(const Names& names, const Dominators& tree, Visit visit) {
    for (std::uint32_t block = 0; block < names.blocks(); ++block) {
        const BlockId id{.index = block};
        if (!tree.reached(id)) {
            continue;
        }
        const std::size_t first = names.first(block);
        for (std::size_t entry = first; entry < names.first(block + 1); ++entry) {
            visit(Position{.block = id, .at = entry - first + 1}, names[entry]);
        }
    }
}

// The first reached definition of each temporary; a second one is a problem.
[[nodiscard]] std::pmr::vector<std::optional<Position>>
find_definitions(const Graph& graph, const Names& names, const Dominators& tree, Findings& findings,
                 std::pmr::memory_resource* memory) {
    std::pmr::vector<std::optional<Position>> definitions(graph.temps.size(), memory);
    for_each_reached(names, tree, [&](Position where, const Named& named) {
        if (!named.defined) {
            return;
        }
        std::optional<Position>& definition = definitions[named.defined->index];
        if (definition) {
            findings.add(Rule::definitions, where,
                         std::format("{} is defined again", temp_text(*named.defined)));
        } else {
            definition = where;
        }
    });
    return definitions;
}

// A temporary that only unreached blocks name is theirs, and is not judged.
void check_mentioned(const Graph& graph, const Names& names, Findings& findings,
                     std::pmr::memory_resource* memory) {
    std::pmr::vector<bool> mentioned(graph.temps.size(), false, memory);
    for (std::size_t entry = 0; entry < names.size(); ++entry) {
        const Named named = names[entry];
        if (named.defined) {
            mentioned[named.defined->index] = true;
        }
        for (const TempId temp : named.read) {
            mentioned[temp.index] = true;
        }
    }
    for (std::uint32_t at = 0; at < graph.temps.size(); ++at) {
        if (!mentioned[at]) {
            findings.add(Rule::definitions,
                         std::format("no instruction defines {}", temp_text(TempId{.index = at})));
        }
    }
}

}  // namespace

// Rule 2: each temporary has one definition, which dominates each use.
void check_definitions(const Graph& graph, const Names& names, const Dominators& tree,
                       Findings& findings, std::pmr::memory_resource* memory) {
    const std::pmr::vector<std::optional<Position>> definitions =
        find_definitions(graph, names, tree, findings, memory);
    for_each_reached(names, tree, [&](Position where, const Named& named) {
        for (const TempId temp : named.read) {
            const std::optional<Position>& definition = definitions[temp.index];
            if (!definition || !precedes(tree, *definition, where)) {
                findings.add(
                    Rule::definitions, where,
                    std::format("{} is used where it may not be defined", temp_text(temp)));
            }
        }
    });
    check_mentioned(graph, names, findings, memory);
}

namespace {

// By entry, as Names numbers them, with none for a terminator: the owned temporaries consumed
// there, sorted. Only an owned one has something to consume. They lie in one list.
class Taken {
public:
    Taken(const Graph& graph, const Names& names, std::pmr::memory_resource* memory)
        : ends_{memory} {
        ends_.reserve(names.size());
        temps_.reserve(names.size());
        for (const Block& block : graph.blocks) {
            for (const Instruction& instruction : block.instructions) {
                const std::size_t first = temps_.size();
                consumed_into(instruction, temps_);
                const auto added = temps_.begin() + static_cast<std::ptrdiff_t>(first);
                temps_.erase(std::remove_if(
                                 added, temps_.end(),
                                 [&graph](TempId temp) { return !graph.temps[temp.index].owned; }),
                             temps_.end());
                std::ranges::sort(std::span{temps_}.subspan(first));
                ends_.push_back(temps_.size());
            }
            ends_.push_back(temps_.size());
        }
    }

    [[nodiscard]] std::span<const TempId> operator[](std::size_t entry) const noexcept {
        const std::size_t first = entry == 0 ? 0 : ends_[entry - 1];
        return std::span{temps_}.subspan(first, ends_[entry] - first);
    }

private:
    std::pmr::vector<std::size_t> ends_;
    std::vector<TempId> temps_;  // consumed_into fills a plain one
};

// The first instruction that consumes each temporary; a second one is a problem.
[[nodiscard]] std::pmr::vector<std::optional<Position>>
find_consumers(const Graph& graph, const Names& names, const Dominators& tree, const Taken& taken,
               Findings& findings, std::pmr::memory_resource* memory) {
    std::pmr::vector<std::optional<Position>> consumers(graph.temps.size(), memory);
    for_each_reached(names, tree, [&](Position where, const Named& /*named*/) {
        for (const TempId temp : taken[names.first(where.block.index) + where.at - 1]) {
            std::optional<Position>& consumer = consumers[temp.index];
            if (consumer) {
                findings.add(Rule::consumption, where,
                             std::format("{} is consumed again", temp_text(temp)));
            } else {
                consumer = where;
            }
        }
    });
    return consumers;
}

}  // namespace

// Rule 4, the first half: an owned temporary is consumed by one instruction at most, and each
// other use of it dominates that one.
void check_consumption(const Graph& graph, const Names& names, const Dominators& tree,
                       Findings& findings, std::pmr::memory_resource* memory) {
    const Taken taken{graph, names, memory};
    const std::pmr::vector<std::optional<Position>> consumers =
        find_consumers(graph, names, tree, taken, findings, memory);
    std::pmr::vector<TempId> read{memory};  // of one entry, sorted
    for_each_reached(names, tree, [&](Position where, const Named& named) {
        const std::span<const TempId> here = taken[names.first(where.block.index) + where.at - 1];
        read.assign(named.read.begin(), named.read.end());
        std::ranges::sort(read);
        for (const TempId temp : read) {
            const std::optional<Position>& consumer = consumers[temp.index];
            if (consumer && !std::ranges::binary_search(here, temp) &&
                !precedes(tree, where, *consumer)) {
                findings.add(
                    Rule::consumption, where,
                    std::format("{} is used where it may be consumed already", temp_text(temp)));
            }
        }
        // The instruction that consumes it may name it for that and for nothing else.
        for (const TempId temp : here) {
            if (std::ranges::equal_range(read, temp).size() >
                std::ranges::equal_range(here, temp).size()) {
                findings.add(
                    Rule::consumption, where,
                    std::format("{} is consumed and used by one instruction", temp_text(temp)));
            }
        }
    });
}

namespace {

// The case that the failure edge of a test of a built-in case implies.
[[nodiscard]] constexpr std::optional<std::string_view> other_case(std::string_view name) noexcept {
    if (name == "ok") {
        return "err";
    }
    if (name == "err") {
        return "ok";
    }
    if (name == "some") {
        return "none";
    }
    if (name == "none") {
        return "some";
    }
    return std::nullopt;
}

// Calls visit with the root and the way of each value that the instruction takes out of a payload,
// or out of a part of one, or lends there, and with what is done to it: a part of an Unpack that no
// binding takes is cleaned where it is.
template <class Visit> void for_each_payload_taken(const Instruction& instruction, Visit visit) {
    if (const auto* read = std::get_if<Read>(&instruction.data)) {
        const bool moves = read->access == Access::move || read->access == Access::transfer_open;
        const bool lends =
            read->access == Access::borrow_read || read->access == Access::borrow_edit;
        if ((moves || lends) && std::ranges::contains(read->place.projections,
                                                      ProjectionKind::payload, &Projection::kind)) {
            visit(read->place.root, std::span{read->place.projections},
                  std::string_view{moves ? "moved" : "lent"});
        }
    } else if (const auto* unpack = std::get_if<Unpack>(&instruction.data)) {
        for (const Unpacked& part : unpack->parts) {
            // Every step of a part is a payload; the whole value is in none.
            if (!part.path.empty()) {
                visit(Root{unpack->source}, std::span{part.path},
                      std::string_view{part.binding ? "moved" : "cleaned"});
            }
        }
    }
}

[[nodiscard]] bool takes_payload(const Graph& graph, const Dominators& tree) {
    return std::ranges::any_of(tree.preorder(), [&graph](BlockId block) {
        return std::ranges::any_of(
            graph.blocks[block.index].instructions, [](const Instruction& instruction) {
                bool takes = false;
                for_each_payload_taken(
                    instruction, [&takes](const Root& /*root*/, std::span<const Projection> /*way*/,
                                          std::string_view /*done*/) { takes = true; });
                return takes;
            });
    });
}

// Rule 4, the second half: a payload is moved or lent only where the test for its case holds.
// Places are numbered step by step, and what holds is carried down the dominator tree.
class Payloads {
public:
    Payloads(const Graph& graph, const Dominators& tree, Findings& findings,
             std::pmr::memory_resource* memory)
        : graph_{graph}, tree_{tree}, findings_{findings}, held_(graph.blocks.size(), memory),
          memory_{memory} {}

    void check() {
        find_tests();
        // A block that is waiting, and whether the blocks it dominates are done.
        std::pmr::vector<std::pair<BlockId, bool>> waiting{memory_};
        waiting.reserve(tree_.get().preorder().size());  // each reached block waits once at a time
        waiting.emplace_back(BlockId{.index = 0}, false);
        while (!waiting.empty()) {
            const auto [block, done] = waiting.back();
            waiting.pop_back();
            const std::optional<Held>& held = held_[block.index];
            if (done) {
                if (held) {
                    --holding_[*held];
                }
                continue;
            }
            if (held) {
                ++holding_[*held];
            }
            check_moves(block);
            waiting.emplace_back(block, true);
            for (const BlockId child : tree_.get().children(block)) {
                waiting.emplace_back(child, false);
            }
        }
    }

private:
    // A numbered place, and the case that it is.
    using Held = std::pair<std::uint32_t, std::string_view>;
    // A step from a numbered place. Cases are compared by name, as a built-in one has no symbol.
    using Step = std::tuple<std::uint32_t, ProjectionKind, std::string_view, std::uint32_t,
                            std::optional<TempId>>;

    [[nodiscard]] std::uint32_t root_of(const Root& root) {
        const auto [found, added] = roots_.try_emplace(root, places_);
        places_ += added ? 1U : 0U;
        return found->second;
    }

    [[nodiscard]] std::uint32_t part_of(std::uint32_t whole, const Projection& step) {
        const auto [found, added] = parts_.try_emplace(
            Step{whole, step.kind, step.name, step.position, step.index}, places_);
        places_ += added ? 1U : 0U;
        return found->second;
    }

    // What each block holds of its own: that of the test whose edge is its one way in. The entry
    // has a way in besides its edges.
    void find_tests() {
        std::pmr::vector<std::uint32_t> ways(graph_.get().blocks.size(), memory_);
        ways.front() = 1;
        for (const BlockId block : tree_.get().preorder()) {
            for (const BlockId target : targets(graph_.get().blocks[block.index].terminator)) {
                ++ways[target.index];
            }
        }
        const auto hold = [&](BlockId block, Held held) {
            if (ways[block.index] == 1) {
                held_[block.index] = held;
            }
        };
        for (const BlockId block : tree_.get().preorder()) {
            const auto* test = std::get_if<CaseTest>(&graph_.get().blocks[block.index].terminator);
            if (test == nullptr) {
                continue;
            }
            const CaseSubject& asked = graph_.get().case_subjects[test->subject];
            std::uint32_t place = root_of(asked.place.root);
            for (const Projection& step : asked.place.projections) {
                place = part_of(place, step);
            }
            hold(test->on_match, {place, asked.name});
            const std::optional<std::string_view> other = other_case(asked.name);
            if (!asked.symbol && other) {
                hold(test->on_other, {place, *other});
            }
        }
    }

    // Each payload on the way to what is taken needs its test.
    void check_moves(BlockId id) {
        const Block& block = graph_.get().blocks[id.index];
        for (std::size_t at = 0; at < block.instructions.size(); ++at) {
            for_each_payload_taken(
                block.instructions[at],
                [this, where = Position{.block = id, .at = at + 1}](
                    const Root& root, std::span<const Projection> way, std::string_view done) {
                    check_way(root, way, done, where);
                });
        }
    }

    void check_way(const Root& root, std::span<const Projection> way, std::string_view done,
                   Position where) {
        std::uint32_t place = root_of(root);
        for (const Projection& step : way) {
            if (step.kind == ProjectionKind::payload && holding_[{place, step.name}] == 0) {
                findings_.get().add(
                    Rule::consumption, where,
                    std::format("the payload of .{} is {} where no test has found it", step.name,
                                done));
            }
            place = part_of(place, step);
        }
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const Dominators> tree_;
    std::reference_wrapper<Findings> findings_;
    std::uint32_t places_{};
    std::map<Root, std::uint32_t> roots_;
    std::map<Step, std::uint32_t> parts_;
    std::pmr::vector<std::optional<Held>> held_;  // by BlockId
    std::map<Held, std::uint32_t> holding_;
    std::pmr::memory_resource* memory_;  // for the lists of one walk
};

}  // namespace

// A graph that takes and lends no payload, as most do, has nothing to number and to carry, and
// making the maps of the checker is work of its own.
void check_payloads(const Graph& graph, const Dominators& tree, Findings& findings) {
    if (!takes_payload(graph, tree)) {
        return;
    }
    // Of its own, as that of the graph may be used up, and would then take more than is asked for.
    std::array<std::byte, kPayloadBytes> buffer{};
    std::pmr::monotonic_buffer_resource scratch{buffer.data(), buffer.size()};
    std::pmr::memory_resource* const memory =
        graph.blocks.size() <= kSmallPayloadBlocks ? &scratch : std::pmr::new_delete_resource();
    Payloads{graph, tree, findings, memory}.check();
}

}  // namespace nex::analysis::flow::detail
