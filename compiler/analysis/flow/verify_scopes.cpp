#include "analysis/flat_map.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/verify.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <memory_resource>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {
namespace {

[[nodiscard]] std::string item_text(const Item& item) {
    if (const auto* local = std::get_if<LocalId>(&item)) {
        return local_text(*local);
    }
    return temp_text(std::get<TempId>(item));
}

// The blocks reached from the entry, each before the blocks it leads to, back edges apart.
[[nodiscard]] std::pmr::vector<BlockId> reverse_postorder(const Graph& graph,
                                                          std::pmr::memory_resource* memory) {
    std::pmr::vector<BlockId> order{memory};
    std::pmr::vector<bool> seen(graph.blocks.size(), false, memory);
    // A block that is waiting, and whether what it leads to is done.
    std::pmr::vector<std::pair<BlockId, bool>> waiting{memory};
    order.reserve(graph.blocks.size());
    waiting.reserve(2 * graph.blocks.size());
    waiting.emplace_back(BlockId{.index = 0}, false);
    while (!waiting.empty()) {
        const auto [block, done] = waiting.back();
        waiting.pop_back();
        if (done) {
            order.push_back(block);
        } else if (!seen[block.index]) {
            seen[block.index] = true;
            waiting.emplace_back(block, true);
            const Targets next = targets(graph.blocks[block.index].terminator);
            for (const BlockId target : next | std::views::reverse) {
                waiting.emplace_back(target, false);
            }
        }
    }
    std::ranges::reverse(order);
    return order;
}

// Rule 3. A stack of open items is a node of a trie, so that two stacks are the same exactly when
// their nodes are. What must hold of a stack is noted at its node, and the trie is walked once. The
// lists of a node are chains through one vector of each kind, in the order they were added.
class Scopes {
public:
    Scopes(const Graph& graph, const Names& names, Findings& findings,
           std::pmr::memory_resource* memory)
        : graph_{graph}, names_{names}, findings_{findings}, stacks_{memory}, begins_{memory},
          uses_{memory}, arrived_(graph.blocks.size(), memory),
          differs_(graph.blocks.size(), false, memory), memory_{memory} {
        // Close to what the walk adds in most graphs, so that they seldom grow.
        stacks_.reserve(graph.locals.size() + 1);
        begins_.reserve(graph.locals.size());
        uses_.reserve(graph.locals.size());
    }

    void check() {
        stacks_.push_back(Stack{});
        arrived_.front() = kRoot;
        for (const BlockId block : reverse_postorder(graph_.get(), memory_)) {
            // A block has no stack where its predecessors differ, or each of them had a marker
            // that does not fit: what follows one fault is not judged.
            const std::optional<Node> in = arrived_[block.index];
            const std::optional<Node> out = in ? walk(block, *in) : std::nullopt;
            if (!out) {
                continue;
            }
            for (const BlockId target : targets(graph_.get().blocks[block.index].terminator)) {
                arrive(target, *out);
            }
        }
        check_notes();
    }

private:
    using Node = std::uint32_t;
    static constexpr Node kRoot = 0;
    static constexpr std::uint32_t kEnd = std::numeric_limits<std::uint32_t>::max();

    // The first and last link of a chain.
    struct Chain {
        std::uint32_t first = kEnd;
        std::uint32_t last = kEnd;
    };

    struct Use {
        Item item;
        Position where{};
        std::uint32_t next = kEnd;
    };

    struct Begun {
        Position where{};
        std::uint32_t next = kEnd;
    };

    struct Stack {
        Item item;  // the top; the root has none
        Node below{};
        std::uint32_t next = kEnd;  // the next of those above the one below
        Chain above;                // of stacks
        Chain begins;               // those that made this stack
        Chain uses;                 // of marked items, where this is the stack
    };

    // Adds the last element of the list to the end of the chain.
    template <class Element>
    static void link(Chain& chain, std::pmr::vector<Element>& list) noexcept {
        const auto added = static_cast<std::uint32_t>(list.size() - 1);
        if (chain.first == kEnd) {
            chain.first = added;
        } else {
            list[chain.last].next = added;
        }
        chain.last = added;
    }

    [[nodiscard]] static std::uint32_t id_of(const Item& item) {
        const auto* local = std::get_if<LocalId>(&item);
        return local != nullptr ? local->index : std::get<TempId>(item).index;
    }

    [[nodiscard]] Node push(Node below, const Item& item) {
        const FlatMap<3, Node>::Key key{below, static_cast<std::uint32_t>(item.index()),
                                        id_of(item)};
        if (const std::optional<Node> found = pushed_.find(key)) {
            return *found;
        }
        const auto made = static_cast<Node>(stacks_.size());
        pushed_.insert(key, made);
        stacks_.push_back({.item = item, .below = below, .above = {}, .begins = {}, .uses = {}});
        link(stacks_[below].above, stacks_);
        return made;
    }

    // The stack at the end of the block; none after a marker that does not fit.
    [[nodiscard]] std::optional<Node> walk(BlockId id, Node node) {
        const Block& block = graph_.get().blocks[id.index];
        const Names& names = names_.get();
        const std::size_t first = names.first(id.index);
        for (std::size_t at = 0; at < block.instructions.size(); ++at) {
            const Position where{.block = id, .at = at + 1};
            const InstructionData& data = block.instructions[at].data;
            if (const auto* begin = std::get_if<Begin>(&data)) {
                node = push(node, begin->item);
                begins_.push_back({.where = where});
                link(stacks_[node].begins, begins_);
            } else if (const auto* end = std::get_if<EndScope>(&data)) {
                if (node == kRoot || stacks_[node].item != end->item) {
                    findings_.get().add(Rule::scopes, where,
                                        std::format("{} ends, and is not the last to have begun",
                                                    item_text(end->item)));
                    return std::nullopt;
                }
                node = stacks_[node].below;
            } else {
                note(node, names[first + at], where);
            }
        }
        const Position last{.block = id, .at = block.instructions.size() + 1};
        note(node, names[first + block.instructions.size()], last);
        if (std::holds_alternative<ReturnTerminator>(block.terminator) && node != kRoot) {
            findings_.get().add(
                Rule::scopes, last,
                std::format("{} is open at the return", item_text(stacks_[node].item)));
        }
        return node;
    }

    // A definition and a write are uses too: an item holds nothing before its begin.
    void note(Node node, const Named& named, Position where) {
        const Graph& graph = graph_.get();
        const auto use = [&](Item item) {
            uses_.push_back({.item = item, .where = where});
            link(stacks_[node].uses, uses_);
        };
        const auto note_temp = [&](TempId temp) {
            if (graph.temps[temp.index].owned) {
                use(temp);
            }
        };
        if (named.defined) {
            note_temp(*named.defined);
        }
        std::ranges::for_each(named.read, note_temp);
        for (const LocalId local : named.locals) {
            if (graph.locals[local.index].marked) {
                use(local);
            }
        }
    }

    void arrive(BlockId target, Node node) {
        if (differs_[target.index]) {
            return;
        }
        std::optional<Node>& there = arrived_[target.index];
        if (!there) {
            there = node;
        } else if (*there != node) {
            differs_[target.index] = true;
            there.reset();
            findings_.get().add(Rule::scopes, {.block = target},
                                "the predecessors arrive with different items open");
        }
    }

    // One walk of the trie, with the number of times each item is open on the way up.
    void check_notes() {
        std::pmr::vector<std::uint32_t> open(graph_.get().locals.size() + graph_.get().temps.size(),
                                             memory_);
        // A stack that is waiting, and whether those above it are done.
        std::pmr::vector<std::pair<Node, bool>> waiting({{kRoot, false}}, memory_);
        while (!waiting.empty()) {
            const auto [node, done] = waiting.back();
            waiting.pop_back();
            const Stack& stack = stacks_[node];
            if (done) {
                --open[slot_of(stack.item)];
                continue;
            }
            if (node != kRoot) {
                enter(stack, open[slot_of(stack.item)]);
                waiting.emplace_back(node, true);
            }
            check_uses(stack, open);
            for (Node above = stack.above.first; above != kEnd; above = stacks_[above].next) {
                waiting.emplace_back(above, false);
            }
        }
    }

    void enter(const Stack& stack, std::uint32_t& count) {
        if (count != 0) {
            for (std::uint32_t at = stack.begins.first; at != kEnd; at = begins_[at].next) {
                findings_.get().add(
                    Rule::scopes, begins_[at].where,
                    std::format("{} begins while it is open", item_text(stack.item)));
            }
        }
        ++count;
    }

    // Where an item's count of the times it is open lies: the locals first, then the temporaries.
    [[nodiscard]] std::size_t slot_of(const Item& item) const {
        const std::size_t before =
            std::holds_alternative<TempId>(item) ? graph_.get().locals.size() : 0;
        return before + id_of(item);
    }

    void check_uses(const Stack& stack, const std::pmr::vector<std::uint32_t>& open) {
        for (std::uint32_t at = stack.uses.first; at != kEnd; at = uses_[at].next) {
            const Use& use = uses_[at];
            if (open[slot_of(use.item)] == 0) {
                findings_.get().add(
                    Rule::scopes, use.where,
                    std::format("{} is used while it is not open", item_text(use.item)));
            }
        }
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const Names> names_;
    std::reference_wrapper<Findings> findings_;
    std::pmr::vector<Stack> stacks_;
    std::pmr::vector<Begun> begins_;
    std::pmr::vector<Use> uses_;
    FlatMap<3, Node> pushed_;  // by the stack below, the kind of the item and its ID
    std::pmr::vector<std::optional<Node>> arrived_;  // by BlockId
    std::pmr::vector<bool> differs_;                 // by BlockId
    std::pmr::memory_resource* memory_;              // for the lists of one walk
};

}  // namespace

void check_scopes(const Graph& graph, const Names& names, Findings& findings,
                  std::pmr::memory_resource* memory) {
    Scopes{graph, names, findings, memory}.check();
}

}  // namespace nex::analysis::flow::detail
