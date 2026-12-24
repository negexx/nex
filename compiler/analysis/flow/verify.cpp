// The six rules of the spec's Verifier section. Rule 1 comes first and alone: the others read the
// graph through its IDs and targets.
#include "analysis/analysis.hpp"
#include "analysis/flat_map.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <memory_resource>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow {
namespace {

// The bytes that the lists of one graph may take from the stack before they take from the heap.
constexpr std::size_t kScratchBytes = 4096;
// The most blocks of a graph that keeps its lists until all of it is checked.
constexpr std::size_t kSmallGraphBlocks = 256;

using detail::Dominators;
using detail::Mentions;
using detail::mentions_into;
using detail::Targets;
using detail::targets;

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

[[nodiscard]] std::string temp_text(TempId temp) { return std::format("%{}", temp.index + 1); }

[[nodiscard]] std::string local_text(LocalId local) { return std::format("local {}", local.index); }

[[nodiscard]] std::string item_text(const Item& item) {
    if (const auto* local = std::get_if<LocalId>(&item)) {
        return local_text(*local);
    }
    return temp_text(std::get<TempId>(item));
}

// Rule 1: there is an entry, each block has a terminator, each ID points into its table and each
// element of a place has an index, and the origin of a result is an argument.
class Structure {
public:
    Structure(const Graph& graph, const TypeTable& types, Findings& findings)
        : graph_{graph}, types_{types}, findings_{findings} {}

    void check(const Names& names) {
        check_tables();
        if (graph_.get().blocks.empty()) {
            findings_.get().add(Rule::structure, "the graph has no entry block");
        }
        for (std::uint32_t at = 0; at < graph_.get().blocks.size(); ++at) {
            check_block(BlockId{.index = at}, names);
        }
    }

private:
    void check_tables() {
        const Graph& graph = graph_.get();
        for (const Local& local : graph.locals) {
            check_type(local.type);
        }
        for (const Temp& temp : graph.temps) {
            check_type(temp.type);
        }
        std::vector<LocalId> own = graph.parameters;
        if (graph.result) {
            own.push_back(*graph.result);
        }
        for (const LocalId local : own) {
            if (local.index >= graph.locals.size()) {
                findings_.get().add(Rule::structure,
                                    std::format("{} is not a local", local_text(local)));
            }
        }
    }

    void check_type(TypeRef type) {
        if (type.index >= types_.get().size()) {
            findings_.get().add(Rule::structure,
                                std::format("type {} is not in the table", type.index));
        }
    }

    void check_block(BlockId id, const Names& names) {
        const Block& block = graph_.get().blocks[id.index];
        for (std::size_t at = 0; at < block.instructions.size(); ++at) {
            const Position where{.block = id, .at = at + 1};
            const InstructionData& data = block.instructions[at].data;
            if (const auto* begin = std::get_if<Begin>(&data)) {
                check_item(begin->item, where);
            } else if (const auto* end = std::get_if<EndScope>(&data)) {
                check_item(end->item, where);
            } else if (const auto* read = std::get_if<Read>(&data)) {
                check_place(read->place, where);
            } else if (const auto* store = std::get_if<Store>(&data)) {
                check_place(store->place, where);
            } else if (const auto* call = std::get_if<CallInstr>(&data)) {
                check_call(*call, where);
            } else if (const auto* made = std::get_if<Aggregate>(&data);
                       made != nullptr && made->kind == AggregateKind::open_case &&
                       made->open_name >= graph_.get().open_names.size()) {
                findings_.get().add(Rule::structure, where,
                                    std::format("there is no open name {}", made->open_name));
            }
            check_named(names[names.first(id.index) + at], where);
        }
        const Position last{.block = id, .at = block.instructions.size() + 1};
        if (std::holds_alternative<std::monostate>(block.terminator)) {
            findings_.get().add(Rule::structure, last, "the block has no terminator");
        }
        check_named(names[names.first(id.index) + block.instructions.size()], last);
        if (const auto* test = std::get_if<CaseTest>(&block.terminator)) {
            if (test->subject >= graph_.get().case_subjects.size()) {
                findings_.get().add(Rule::structure, last,
                                    std::format("there is no case subject {}", test->subject));
            } else {
                check_place(graph_.get().case_subjects[test->subject].place, last);
            }
        }
        for (const BlockId target : targets(block.terminator)) {
            if (target.index >= graph_.get().blocks.size()) {
                findings_.get().add(Rule::structure, last,
                                    std::format("there is no block {}", target.index));
            }
        }
    }

    void check_call(const CallInstr& call, Position where) {
        if (call.origin && *call.origin >= call.arguments.size()) {
            findings_.get().add(Rule::structure, where, "the origin is not an argument");
        }
        if (call.callee.index >= graph_.get().callees.size()) {
            findings_.get().add(Rule::structure, where,
                                std::format("there is no callee {}", call.callee.index));
        }
    }

    // An element step names the temporary that holds its index.
    void check_place(const Place& place, Position where) {
        if (std::ranges::any_of(place.projections, [](const Projection& step) {
                return step.kind == ProjectionKind::element && !step.index;
            })) {
            findings_.get().add(Rule::structure, where, "an element has no index");
        }
    }

    void check_named(const Named& named, Position where) {
        if (named.defined) {
            check_temp(*named.defined, where);
        }
        for (const TempId temp : named.read) {
            check_temp(temp, where);
        }
        for (const LocalId local : named.locals) {
            check_local(local, where);
        }
    }

    void check_item(const Item& item, Position where) {
        if (const auto* local = std::get_if<LocalId>(&item)) {
            check_local(*local, where);
        } else {
            check_temp(std::get<TempId>(item), where);
        }
    }

    void check_temp(TempId temp, Position where) {
        if (temp.index >= graph_.get().temps.size()) {
            findings_.get().add(Rule::structure, where,
                                std::format("{} is not a temporary", temp_text(temp)));
        }
    }

    void check_local(LocalId local, Position where) {
        if (local.index >= graph_.get().locals.size()) {
            findings_.get().add(Rule::structure, where,
                                std::format("{} is not a local", local_text(local)));
        }
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const TypeTable> types_;
    std::reference_wrapper<Findings> findings_;
};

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

    [[nodiscard]] static std::uint32_t id_of(const Item& item) noexcept {
        const auto* local = std::get_if<LocalId>(&item);
        return local != nullptr ? local->index : std::get_if<TempId>(&item)->index;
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
    [[nodiscard]] std::size_t slot_of(const Item& item) const noexcept {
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

// The place that the instruction moves a payload out of, or out of a part of one; else none.
[[nodiscard]] const Place* payload_move(const Instruction& instruction) noexcept {
    const auto* read = std::get_if<Read>(&instruction.data);
    const bool moves =
        read != nullptr &&
        (read->access == Access::move || read->access == Access::transfer_open) &&
        std::ranges::contains(read->place.projections, ProjectionKind::payload, &Projection::kind);
    return moves ? &read->place : nullptr;
}

[[nodiscard]] bool moves_payload(const Graph& graph, const Dominators& tree) {
    return std::ranges::any_of(tree.preorder(), [&graph](BlockId block) {
        return std::ranges::any_of(
            graph.blocks[block.index].instructions,
            [](const Instruction& instruction) { return payload_move(instruction) != nullptr; });
    });
}

// Rule 4, the second half: a payload is moved only where the test for its case holds. Places are
// numbered step by step, and what holds is carried down the dominator tree.
class Payloads {
public:
    Payloads(const Graph& graph, const Dominators& tree, Findings& findings)
        : graph_{graph}, tree_{tree}, findings_{findings} {}

    void check() {
        held_.resize(graph_.get().blocks.size());
        find_tests();
        // A block that is waiting, and whether the blocks it dominates are done.
        std::vector<std::pair<BlockId, bool>> waiting{{BlockId{.index = 0}, false}};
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
        std::vector<std::uint32_t> ways(graph_.get().blocks.size());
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

    // Each payload on the way to what is moved needs its test.
    void check_moves(BlockId id) {
        const Block& block = graph_.get().blocks[id.index];
        for (std::size_t at = 0; at < block.instructions.size(); ++at) {
            const Place* moved = payload_move(block.instructions[at]);
            if (moved == nullptr) {
                continue;
            }
            std::uint32_t place = root_of(moved->root);
            for (const Projection& step : moved->projections) {
                if (step.kind == ProjectionKind::payload && holding_[{place, step.name}] == 0) {
                    findings_.get().add(
                        Rule::consumption, {.block = id, .at = at + 1},
                        std::format("the payload of .{} is moved where no test has found it",
                                    step.name));
                }
                place = part_of(place, step);
            }
        }
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const Dominators> tree_;
    std::reference_wrapper<Findings> findings_;
    std::uint32_t places_{};
    std::map<Root, std::uint32_t> roots_;
    std::map<Step, std::uint32_t> parts_;
    std::vector<std::optional<Held>> held_;  // by BlockId
    std::map<Held, std::uint32_t> holding_;
};

[[nodiscard]] constexpr bool covers_nothing(Span span) noexcept { return span.end <= span.begin; }

void check_block_spans(const Block& block, BlockId id, Findings& findings) {
    if (covers_nothing(block.span)) {
        findings.add(Rule::spans, {.block = id}, "the block has an empty span");
    }
    for (std::size_t at = 0; at < block.instructions.size(); ++at) {
        if (covers_nothing(block.instructions[at].span)) {
            findings.add(Rule::spans, {.block = id, .at = at + 1},
                         "the instruction has an empty span");
        }
    }
    if (covers_nothing(block.terminator_span)) {
        findings.add(Rule::spans, {.block = id, .at = block.instructions.size() + 1},
                     "the terminator has an empty span");
    }
}

// Rule 5: each node has a span that covers something.
void check_spans(const Graph& graph, Findings& findings) {
    for (std::uint32_t at = 0; at < graph.locals.size(); ++at) {
        if (covers_nothing(graph.locals[at].span)) {
            findings.add(Rule::spans,
                         std::format("{} has an empty span", local_text(LocalId{.index = at})));
        }
    }
    for (std::uint32_t at = 0; at < graph.temps.size(); ++at) {
        if (covers_nothing(graph.temps[at].span)) {
            findings.add(Rule::spans,
                         std::format("{} has an empty span", temp_text(TempId{.index = at})));
        }
    }
    for (std::uint32_t at = 0; at < graph.blocks.size(); ++at) {
        check_block_spans(graph.blocks[at], BlockId{.index = at}, findings);
    }
}

[[nodiscard]] bool has_open_field(const Place& place) {
    return std::ranges::contains(place.projections, ProjectionKind::open_field, &Projection::kind);
}

// The mark that the instruction carries, if any.
[[nodiscard]] std::optional<std::string_view> open_mark(const Graph& graph,
                                                        const InstructionData& data) {
    if (const auto* read = std::get_if<Read>(&data)) {
        if (read->access == Access::transfer_open || read->access == Access::access_open) {
            return "an access is open";
        }
        if (has_open_field(read->place)) {
            return "a field is open";
        }
    } else if (const auto* store = std::get_if<Store>(&data)) {
        if (has_open_field(store->place)) {
            return "a field is open";
        }
    } else if (const auto* call = std::get_if<CallInstr>(&data)) {
        if (graph.callees[call->callee.index].kind == CalleeKind::open ||
            std::ranges::contains(call->arguments, ArgumentMode::open, &Argument::mode)) {
            return "a call is open";
        }
    } else if (const auto* made = std::get_if<Aggregate>(&data)) {
        if (made->kind == AggregateKind::open_case) {
            return "a case is open";
        }
    } else if (std::holds_alternative<OpenValue>(data)) {
        return "a value is open";
    }
    return std::nullopt;
}

void check_open_types(const Graph& graph, const TypeTable& types, Findings& findings) {
    for (std::uint32_t at = 0; at < graph.locals.size(); ++at) {
        if (is_open_type(types, graph.locals[at].type)) {
            findings.add(Rule::resolved,
                         std::format("the type of {} is open", local_text(LocalId{.index = at})));
        }
    }
    for (std::uint32_t at = 0; at < graph.temps.size(); ++at) {
        if (is_open_type(types, graph.temps[at].type)) {
            findings.add(Rule::resolved,
                         std::format("the type of {} is open", temp_text(TempId{.index = at})));
        }
    }
}

// Rule 6: no mark is left.
void check_resolved(const Graph& graph, const TypeTable& types, Findings& findings) {
    check_open_types(graph, types, findings);
    for (std::uint32_t at = 0; at < graph.blocks.size(); ++at) {
        const Block& block = graph.blocks[at];
        const BlockId id{.index = at};
        for (std::size_t i = 0; i < block.instructions.size(); ++i) {
            if (const auto mark = open_mark(graph, block.instructions[i].data)) {
                findings.add(Rule::resolved, {.block = id, .at = i + 1}, std::string{*mark});
            }
        }
        const auto* test = std::get_if<CaseTest>(&block.terminator);
        if (test != nullptr && has_open_field(graph.case_subjects[test->subject].place)) {
            findings.add(Rule::resolved, {.block = id, .at = block.instructions.size() + 1},
                         "a field is open");
        }
    }
}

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
    Structure{graph, types, findings}.check(names);
    if (!findings.empty()) {
        return std::move(findings).sorted();
    }
    const Dominators tree{graph};
    check_definitions(graph, names, tree, findings, memory);
    Scopes{graph, names, findings, memory}.check();
    check_consumption(graph, names, tree, findings, memory);
    // A graph that moves no payload, as most do, has nothing to number and to carry, and making
    // the maps of the checker is work of its own.
    if (moves_payload(graph, tree)) {
        Payloads{graph, tree, findings}.check();
    }
    check_spans(graph, findings);
    if (mode == VerifyMode::resolved) {
        check_resolved(graph, types, findings);
    }
    return std::move(findings).sorted();
}

}  // namespace nex::analysis::flow
