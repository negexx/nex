// Appends to one graph (slice 7 spec, Scopes and exits): its blocks, the stack of open items,
// statement lifetimes, hoisting before a rejoining fork and the shared exit chains. The lowering
// decides what is emitted and in which order; the builder decides where the markers go.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flat_map.hpp"
#include "analysis/flow/graph.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {

// Where a call needs a current block and there is none, it throws std::logic_error: that is a fault
// of the lowering, and not of the program that is lowered.
class GraphBuilder {
public:
    // The graph must have no block yet, and must outlive the builder or its next reset.
    explicit GraphBuilder(Graph& graph);
    // Starts on another such graph, as a new builder would, and keeps the storage.
    void reset(Graph& graph);

    [[nodiscard]] BlockId new_block(Span span);
    // Continues to append there.
    void switch_to(BlockId block) noexcept;
    // None after a terminator.
    [[nodiscard]] std::optional<BlockId> current() const noexcept;
    [[nodiscard]] TempId temp(TypeRef type, Span span, TempKind kind, bool owned);
    [[nodiscard]] LocalId local(Local local);
    void emit(InstructionData data, Span span);
    // There is no current block afterwards.
    void terminate(Terminator terminator, Span span);

    // The markers of an item that the lowering ends itself. begin pushes it and end pops it, so it
    // must be the last that is open. With no current block, end pops and emits nothing.
    void begin(Item item, Span span);
    void end(Item item, Span span);

    // What the graph keeps beside its instructions and blocks (see graph.hpp).
    [[nodiscard]] CalleeId add_callee(const Callee& callee);
    [[nodiscard]] std::uint32_t add_open_name(std::string_view name);
    [[nodiscard]] CaseTest case_test(CaseSubject subject, BlockId on_match, BlockId on_other);

    // An owned temporary, or a hidden local such as a join local, of the current statement: it ends
    // with the statement. It is begun here, or, while a region of the statement is open, in the
    // block where the outermost open region of that statement branched.
    void begin_owned(TempId temp, Span span);
    void begin_join(LocalId local, Span span);

    // Statements nest. begin_owned, begin_join, end_statement and the two calls for regions work on
    // the innermost one, and there must be one.
    void begin_statement();
    // Ends what has the statement's lifetime, the last begun first. With no current block, it pops
    // and emits nothing. The regions of the statement must be closed.
    void end_statement(Span span);

    // A rejoining fork of the current statement starts: until the region closes, what the statement
    // makes is begun in the current block. That is the block where the fork branches, or one before
    // it that all of the fork passes, as where the first operand of `&&` forks itself. No item may
    // be begun there with begin afterwards.
    void open_region();
    // The arms are done, and what they began with begin has ended.
    void close_region();

    // Leaves from the current block through every open item to the return. While a region is open,
    // the jump is filled in when the outermost one closes, as more may still be hoisted below it.
    void exit(Span span);

private:
    using NodeId = std::uint32_t;

    // Stands for each item that a region has hoisted, in order.
    struct Hoisted {
        std::uint32_t region{};
    };

    // One entry of a stack of open items. The stacks are persistent: a node never changes what it
    // stands for, so an exit keeps the node that was on top.
    struct Node {
        NodeId below{};  // the root is below itself
        std::variant<Item, Hoisted> top;
        // The node of the same items with no Hoisted on it or below it; itself where that is so
        // already. Items in one order have one such node, and so one exit chain.
        std::optional<NodeId> settled = std::nullopt;
        std::optional<BlockId> chain = std::nullopt;  // of a settled node
    };

    struct Region {
        BlockId fork{};
        std::vector<Item> items;  // hoisted into the fork
    };

    struct Statement {
        std::size_t first{};     // where its items start in held_
        std::uint32_t open{};    // the regions of this statement that are open
        std::uint32_t region{};  // the outermost of them
    };

    // An exit that was taken while a region was open.
    struct Exit {
        BlockId from{};
        NodeId open{};
        Span span{};
    };

    [[nodiscard]] BlockId here() const;
    [[nodiscard]] Block& block(BlockId id);
    void write_begin(BlockId at, const Item& item, Span span);
    void hold(const Item& item, Span span);
    void push(const Item& item);
    // The settled node of the item on a settled node.
    [[nodiscard]] NodeId settled_push(NodeId below, const Item& item);
    // The settled node of a node. Only once no region is open, when nothing more is hoisted.
    [[nodiscard]] NodeId settle(NodeId node);
    // The block that ends every item of a settled node and returns, made if it is not there.
    [[nodiscard]] BlockId chain(NodeId node, Span span);
    [[nodiscard]] BlockId new_chain_block(Span span);
    void patch_exits();

    static constexpr NodeId kRoot = 0;

    std::reference_wrapper<Graph> graph_;
    std::optional<BlockId> current_;
    std::vector<Node> nodes_;     // the first is the root
    FlatMap<3, NodeId> settled_;  // by the node below, the kind of the item and its ID
    NodeId top_{kRoot};
    std::vector<Statement> statements_;
    // Of the lifetimes of the statements that are open, in the order they began. Only the
    // innermost statement takes one, so those of each lie together.
    std::vector<Item> held_;
    std::vector<Region> regions_;
    std::uint32_t open_regions_{};  // of every statement
    std::vector<Exit> exits_;
    std::vector<NodeId> walked_;  // the nodes that settle or chain passed on its way down
};

}  // namespace nex::analysis::flow::detail
