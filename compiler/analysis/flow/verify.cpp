// The six rules of the spec's Verifier section. Rule 1 comes first and alone: the others read the
// graph through its IDs and targets.
#include "analysis/analysis.hpp"
#include "analysis/flow/dominators.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow {
namespace {

using detail::Dominators;
using detail::successors;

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

// What an instruction or a terminator names. A marker names nothing here, as it is no use.
struct Named {
    std::optional<TempId> defined = std::nullopt;
    std::vector<TempId> read;
    std::vector<LocalId> locals;  // read or written
};

// By block: each instruction, then the terminator.
using Names = std::vector<std::vector<Named>>;

void add_place(Named& named, const Place& place) {
    if (const auto* temp = std::get_if<TempId>(&place.root)) {
        named.read.push_back(*temp);
    } else {
        named.locals.push_back(std::get<LocalId>(place.root));
    }
    for (const Projection& step : place.projections) {
        if (step.index) {
            named.read.push_back(*step.index);
        }
    }
}

[[nodiscard]] Named names_of(const Read& read) {
    Named named{.defined = read.result, .read = {}, .locals = {}};
    add_place(named, read.place);
    return named;
}

[[nodiscard]] Named names_of(const Const& made) {
    return {.defined = made.result, .read = {}, .locals = {}};
}

[[nodiscard]] Named names_of(const Static& made) {
    return {.defined = made.result, .read = {}, .locals = {}};
}

[[nodiscard]] Named names_of(const DefaultValue& made) {
    return {.defined = made.result, .read = {}, .locals = {}};
}

[[nodiscard]] Named names_of(const OpenValue& made) {
    return {.defined = made.result, .read = {}, .locals = {}};
}

[[nodiscard]] Named names_of(const UnaryInstr& unary) {
    return {.defined = unary.result, .read = {unary.operand}, .locals = {}};
}

[[nodiscard]] Named names_of(const BinaryInstr& binary) {
    return {.defined = binary.result, .read = {binary.lhs, binary.rhs}, .locals = {}};
}

[[nodiscard]] Named names_of(const Convert& convert) {
    return {.defined = convert.result, .read = {convert.operand}, .locals = {}};
}

[[nodiscard]] Named names_of(const Len& len) {
    return {.defined = len.result, .read = {len.base}, .locals = {}};
}

[[nodiscard]] Named names_of(const CheckIndex& check) {
    return {.read = {check.index, check.length}, .locals = {}};
}

[[nodiscard]] Named names_of(const CheckRange& check) {
    return {.read = {check.lower, check.upper, check.length}, .locals = {}};
}

[[nodiscard]] Named names_of(const Subview& view) {
    return {.defined = view.result, .read = {view.base, view.lower, view.upper}, .locals = {}};
}

[[nodiscard]] Named names_of(const CallInstr& call) {
    return {.defined = call.result,
            .read = call.arguments | std::views::transform(&Argument::value) |
                    std::ranges::to<std::vector>(),
            .locals = {}};
}

[[nodiscard]] Named names_of(const Aggregate& made) {
    return {.defined = made.result,
            .read =
                made.parts | std::views::transform(&Part::value) | std::ranges::to<std::vector>(),
            .locals = {}};
}

[[nodiscard]] Named names_of(const Init& init) {
    Named named{.read = {}, .locals = {init.local}};
    if (init.value) {
        named.read.push_back(*init.value);
    }
    return named;
}

[[nodiscard]] Named names_of(const Store& store) {
    Named named{.read = {store.value}, .locals = {}};
    add_place(named, store.place);
    return named;
}

[[nodiscard]] Named names_of(const FailTest& fail) { return {.read = {fail.error}, .locals = {}}; }

[[nodiscard]] Named names_of(const Begin& /*begin*/) { return {}; }

[[nodiscard]] Named names_of(const EndScope& /*end*/) { return {}; }

[[nodiscard]] Named names_of(const Terminator& end) {
    Named named;
    if (const auto* branch = std::get_if<Branch>(&end)) {
        named.read.push_back(branch->condition);
    } else if (const auto* test = std::get_if<CaseTest>(&end)) {
        add_place(named, test->place);
    }
    return named;
}

[[nodiscard]] Names names_in(const Graph& graph) {
    Names names;
    names.reserve(graph.blocks.size());
    for (const Block& block : graph.blocks) {
        std::vector<Named>& of_block = names.emplace_back();
        of_block.reserve(block.instructions.size() + 1);
        for (const Instruction& instruction : block.instructions) {
            of_block.push_back(
                std::visit([](const auto& data) { return names_of(data); }, instruction.data));
        }
        of_block.push_back(names_of(block.terminator));
    }
    return names;
}

[[nodiscard]] std::string temp_text(TempId temp) { return std::format("%{}", temp.index + 1); }

[[nodiscard]] std::string local_text(LocalId local) { return std::format("local {}", local.index); }

[[nodiscard]] std::string item_text(const Item& item) {
    if (const auto* local = std::get_if<LocalId>(&item)) {
        return local_text(*local);
    }
    return temp_text(std::get<TempId>(item));
}

// Rule 1: there is an entry, each block has a terminator, each ID points into its table and each
// element of a place has an index.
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
            check_block(BlockId{.index = at}, names[at]);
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

    void check_block(BlockId id, const std::vector<Named>& names) {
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
            }
            check_named(names[at], where);
        }
        const Position last{.block = id, .at = block.instructions.size() + 1};
        if (std::holds_alternative<std::monostate>(block.terminator)) {
            findings_.get().add(Rule::structure, last, "the block has no terminator");
        }
        check_named(names.back(), last);
        if (const auto* test = std::get_if<CaseTest>(&block.terminator)) {
            check_place(test->place, last);
        }
        for (const BlockId target : successors(block.terminator)) {
            if (target.index >= graph_.get().blocks.size()) {
                findings_.get().add(Rule::structure, last,
                                    std::format("there is no block {}", target.index));
            }
        }
    }

    // An element is of an index, which is a temporary that holds it.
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
    for (std::uint32_t block = 0; block < names.size(); ++block) {
        const BlockId id{.index = block};
        if (!tree.reached(id)) {
            continue;
        }
        for (std::size_t at = 0; at < names[block].size(); ++at) {
            visit(Position{.block = id, .at = at + 1}, names[block][at]);
        }
    }
}

// The first reached definition of each temporary; a second one is a problem.
[[nodiscard]] std::vector<std::optional<Position>> find_definitions(const Graph& graph,
                                                                    const Names& names,
                                                                    const Dominators& tree,
                                                                    Findings& findings) {
    std::vector<std::optional<Position>> definitions(graph.temps.size());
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
void check_mentioned(const Graph& graph, const Names& names, Findings& findings) {
    std::vector<bool> mentioned(graph.temps.size());
    for (const Named& named : names | std::views::join) {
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
                       Findings& findings) {
    const std::vector<std::optional<Position>> definitions =
        find_definitions(graph, names, tree, findings);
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
    check_mentioned(graph, names, findings);
}

// The blocks reached from the entry, each before the blocks it leads to, back edges apart.
[[nodiscard]] std::vector<BlockId> reverse_postorder(const Graph& graph) {
    std::vector<BlockId> order;
    std::vector<bool> seen(graph.blocks.size());
    // A block that is waiting, and whether what it leads to is done.
    std::vector<std::pair<BlockId, bool>> waiting{{BlockId{.index = 0}, false}};
    while (!waiting.empty()) {
        const auto [block, done] = waiting.back();
        waiting.pop_back();
        if (done) {
            order.push_back(block);
        } else if (!seen[block.index]) {
            seen[block.index] = true;
            waiting.emplace_back(block, true);
            const std::vector<BlockId> next = successors(graph.blocks[block.index].terminator);
            for (const BlockId target : next | std::views::reverse) {
                waiting.emplace_back(target, false);
            }
        }
    }
    std::ranges::reverse(order);
    return order;
}

// Rule 3. A stack of open items is a node of a trie, so that two stacks are the same exactly when
// their nodes are. What must hold of a stack is noted at its node, and the trie is walked once.
class Scopes {
public:
    Scopes(const Graph& graph, const Names& names, Findings& findings)
        : graph_{graph}, names_{names}, findings_{findings}, arrived_(graph.blocks.size()),
          differs_(graph.blocks.size()) {}

    void check() {
        arrived_.front() = kRoot;
        for (const BlockId block : reverse_postorder(graph_.get())) {
            // A block has no stack where its predecessors differ, or each of them had a marker
            // that does not fit: what follows one fault is not judged.
            const std::optional<Node> in = arrived_[block.index];
            const std::optional<Node> out = in ? walk(block, *in) : std::nullopt;
            if (!out) {
                continue;
            }
            for (const BlockId target : successors(graph_.get().blocks[block.index].terminator)) {
                arrive(target, *out);
            }
        }
        check_notes();
    }

private:
    using Node = std::uint32_t;
    static constexpr Node kRoot = 0;

    struct Use {
        Item item;
        Position where{};
    };

    struct Stack {
        Item item;  // the top; the root has none
        Node below{};
        std::vector<Node> above;
        std::vector<Position> begins;  // those that made this stack
        std::vector<Use> uses;         // of marked items, where this is the stack
    };

    [[nodiscard]] Node push(Node below, const Item& item) {
        const auto [found, added] =
            pushed_.try_emplace({below, item}, static_cast<Node>(stacks_.size()));
        if (added) {
            stacks_.push_back(
                {.item = item, .below = below, .above = {}, .begins = {}, .uses = {}});
            stacks_[below].above.push_back(found->second);
        }
        return found->second;
    }

    // The stack at the end of the block; none after a marker that does not fit.
    [[nodiscard]] std::optional<Node> walk(BlockId id, Node node) {
        const Block& block = graph_.get().blocks[id.index];
        const std::vector<Named>& names = names_.get()[id.index];
        for (std::size_t at = 0; at < block.instructions.size(); ++at) {
            const Position where{.block = id, .at = at + 1};
            const InstructionData& data = block.instructions[at].data;
            if (const auto* begin = std::get_if<Begin>(&data)) {
                node = push(node, begin->item);
                stacks_[node].begins.push_back(where);
            } else if (const auto* end = std::get_if<EndScope>(&data)) {
                if (node == kRoot || stacks_[node].item != end->item) {
                    findings_.get().add(Rule::scopes, where,
                                        std::format("{} ends, and is not the last to have begun",
                                                    item_text(end->item)));
                    return std::nullopt;
                }
                node = stacks_[node].below;
            } else {
                note(node, names[at], where);
            }
        }
        const Position last{.block = id, .at = block.instructions.size() + 1};
        note(node, names.back(), last);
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
        std::vector<Use>& uses = stacks_[node].uses;
        const auto note_temp = [&](TempId temp) {
            if (graph.temps[temp.index].owned) {
                uses.push_back({.item = temp, .where = where});
            }
        };
        if (named.defined) {
            note_temp(*named.defined);
        }
        std::ranges::for_each(named.read, note_temp);
        for (const LocalId local : named.locals) {
            if (graph.locals[local.index].marked) {
                uses.push_back({.item = local, .where = where});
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
        std::map<Item, std::uint32_t> open;
        // A stack that is waiting, and whether those above it are done.
        std::vector<std::pair<Node, bool>> waiting{{kRoot, false}};
        while (!waiting.empty()) {
            const auto [node, done] = waiting.back();
            waiting.pop_back();
            const Stack& stack = stacks_[node];
            if (done) {
                --open[stack.item];
                continue;
            }
            if (node != kRoot) {
                enter(stack, open[stack.item]);
                waiting.emplace_back(node, true);
            }
            check_uses(stack, open);
            for (const Node above : stack.above) {
                waiting.emplace_back(above, false);
            }
        }
    }

    void enter(const Stack& stack, std::uint32_t& count) {
        if (count != 0) {
            for (const Position where : stack.begins) {
                findings_.get().add(
                    Rule::scopes, where,
                    std::format("{} begins while it is open", item_text(stack.item)));
            }
        }
        ++count;
    }

    void check_uses(const Stack& stack, std::map<Item, std::uint32_t>& open) {
        for (const Use& use : stack.uses) {
            if (open[use.item] == 0) {
                findings_.get().add(
                    Rule::scopes, use.where,
                    std::format("{} is used while it is not open", item_text(use.item)));
            }
        }
    }

    std::reference_wrapper<const Graph> graph_;
    std::reference_wrapper<const Names> names_;
    std::reference_wrapper<Findings> findings_;
    std::vector<Stack> stacks_{Stack{}};
    std::map<std::pair<Node, Item>, Node> pushed_;
    std::vector<std::optional<Node>> arrived_;  // by BlockId
    std::vector<bool> differs_;                 // by BlockId
};

// By block, then instruction with none for the terminator: the owned temporaries consumed there,
// sorted. Only an owned one has something to consume.
using Taken = std::vector<std::vector<std::vector<TempId>>>;

[[nodiscard]] Taken taken_in(const Graph& graph) {
    Taken taken;
    taken.reserve(graph.blocks.size());
    for (const Block& block : graph.blocks) {
        std::vector<std::vector<TempId>>& of_block = taken.emplace_back();
        of_block.reserve(block.instructions.size() + 1);
        for (const Instruction& instruction : block.instructions) {
            std::vector<TempId>& temps = of_block.emplace_back(consumed(instruction));
            std::erase_if(temps, [&graph](TempId temp) { return !graph.temps[temp.index].owned; });
            std::ranges::sort(temps);
        }
        of_block.emplace_back();
    }
    return taken;
}

// The first instruction that consumes each temporary; a second one is a problem.
[[nodiscard]] std::vector<std::optional<Position>>
find_consumers(const Graph& graph, const Names& names, const Dominators& tree, const Taken& taken,
               Findings& findings) {
    std::vector<std::optional<Position>> consumers(graph.temps.size());
    for_each_reached(names, tree, [&](Position where, const Named& /*named*/) {
        for (const TempId temp : taken[where.block.index][where.at - 1]) {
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
                       Findings& findings) {
    const Taken taken = taken_in(graph);
    const std::vector<std::optional<Position>> consumers =
        find_consumers(graph, names, tree, taken, findings);
    for_each_reached(names, tree, [&](Position where, const Named& named) {
        const std::vector<TempId>& here = taken[where.block.index][where.at - 1];
        std::vector<TempId> read = named.read;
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

// Rule 4, the second half: a payload is moved only where the test for its case holds. Places are
// numbered step by step, and what holds is carried down the dominator tree.
class Payloads {
public:
    Payloads(const Graph& graph, const Dominators& tree, Findings& findings)
        : graph_{graph}, tree_{tree}, findings_{findings}, held_(graph.blocks.size()) {}

    void check() {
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
            for (const BlockId target : successors(graph_.get().blocks[block.index].terminator)) {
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
            std::uint32_t place = root_of(test->place.root);
            for (const Projection& step : test->place.projections) {
                place = part_of(place, step);
            }
            hold(test->on_match, {place, test->name});
            const std::optional<std::string_view> other = other_case(test->name);
            if (!test->symbol && other) {
                hold(test->on_other, {place, *other});
            }
        }
    }

    // Each payload on the way to what is moved needs its test.
    void check_moves(BlockId id) {
        const Block& block = graph_.get().blocks[id.index];
        for (std::size_t at = 0; at < block.instructions.size(); ++at) {
            const auto* read = std::get_if<Read>(&block.instructions[at].data);
            if (read == nullptr ||
                (read->access != Access::move && read->access != Access::transfer_open)) {
                continue;
            }
            std::uint32_t place = root_of(read->place.root);
            for (const Projection& step : read->place.projections) {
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
[[nodiscard]] std::optional<std::string_view> open_mark(const InstructionData& data) {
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
        if (call->callee.kind == CalleeKind::open ||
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
            if (const auto mark = open_mark(block.instructions[i].data)) {
                findings.add(Rule::resolved, {.block = id, .at = i + 1}, std::string{*mark});
            }
        }
        const auto* test = std::get_if<CaseTest>(&block.terminator);
        if (test != nullptr && has_open_field(test->place)) {
            findings.add(Rule::resolved, {.block = id, .at = block.instructions.size() + 1},
                         "a field is open");
        }
    }
}

}  // namespace

std::vector<Problem> verify(const Graph& graph, const TypeTable& types, VerifyMode mode) {
    Findings findings;
    const Names names = names_in(graph);
    Structure{graph, types, findings}.check(names);
    if (!findings.empty()) {
        return std::move(findings).sorted();
    }
    const Dominators tree{graph};
    check_definitions(graph, names, tree, findings);
    Scopes{graph, names, findings}.check();
    check_consumption(graph, names, tree, findings);
    Payloads{graph, tree, findings}.check();
    check_spans(graph, findings);
    if (mode == VerifyMode::resolved) {
        check_resolved(graph, types, findings);
    }
    return std::move(findings).sorted();
}

}  // namespace nex::analysis::flow
