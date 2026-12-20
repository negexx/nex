// The stack of open items is a persistent trie, so that exits with the same items open share their
// chain. While a region is open, items are still added below what is on top: a Hoisted node holds
// their place, and the exits taken then are filled in when no region is open. Every node is settled
// once and every hoisted item is pushed for that once, so the work is linear up to a logarithm.
#include "analysis/flow/builder.hpp"

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "support/source_map.hpp"

#include <cstdint>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::flow::detail {

GraphBuilder::GraphBuilder(Graph& graph) : graph_{graph} {}

BlockId GraphBuilder::new_block(Span span) {
    std::vector<Block>& blocks = graph_.get().blocks;
    blocks.push_back({.instructions = {}, .span = span});
    return {.index = static_cast<std::uint32_t>(blocks.size() - 1)};
}

void GraphBuilder::switch_to(BlockId block) noexcept { current_ = block; }

std::optional<BlockId> GraphBuilder::current() const noexcept { return current_; }

TempId GraphBuilder::temp(TypeRef type, Span span, TempKind kind, bool owned) {
    std::vector<Temp>& temps = graph_.get().temps;
    temps.push_back({.type = type, .span = span, .kind = kind, .owned = owned});
    return {.index = static_cast<std::uint32_t>(temps.size() - 1)};
}

LocalId GraphBuilder::local(Local local) {
    std::vector<Local>& locals = graph_.get().locals;
    locals.push_back(local);
    return {.index = static_cast<std::uint32_t>(locals.size() - 1)};
}

void GraphBuilder::emit(InstructionData data, Span span) {
    block(here()).instructions.push_back({.data = std::move(data), .span = span});
}

void GraphBuilder::terminate(Terminator terminator, Span span) {
    Block& ended = block(here());
    ended.terminator = std::move(terminator);
    ended.terminator_span = span;
    current_.reset();
}

void GraphBuilder::begin(Item item, Span span) {
    write_begin(here(), item, span);
    push(item);
}

void GraphBuilder::end(Item item, Span span) {
    if (current_) {
        emit(EndScope{.item = item}, span);
    }
    top_ = nodes_[top_].below;
}

void GraphBuilder::begin_owned(TempId temp, Span span) { hold(temp, span); }

void GraphBuilder::begin_join(LocalId local, Span span) { hold(local, span); }

void GraphBuilder::begin_statement() { statements_.emplace_back(); }

void GraphBuilder::end_statement(Span span) {
    for (const Item& item : statements_.back().items | std::views::reverse) {
        end(item, span);
    }
    statements_.pop_back();
}

void GraphBuilder::open_region() {
    Statement& statement = statements_.back();
    if (statement.open == 0) {
        statement.region = static_cast<std::uint32_t>(regions_.size());
        regions_.push_back({.fork = here(), .items = {}});
        nodes_.push_back({.below = top_, .top = Hoisted{.region = statement.region}});
        top_ = static_cast<NodeId>(nodes_.size() - 1);
    }
    ++statement.open;
    ++open_regions_;
}

void GraphBuilder::close_region() {
    Statement& statement = statements_.back();
    --statement.open;
    --open_regions_;
    if (statement.open != 0) {
        return;
    }
    // All that the arms began has ended, so the top is the node of the region.
    top_ = nodes_[top_].below;
    if (open_regions_ == 0) {
        patch_exits();
    }
    // Nothing more is hoisted, so the items take their own places.
    for (const Item& item : regions_[statement.region].items) {
        push(item);
    }
}

void GraphBuilder::exit(Span span) {
    const BlockId from = here();
    block(from).terminator_span = span;
    if (open_regions_ == 0) {
        const BlockId target = chain(top_, span);
        block(from).terminator = Jump{.target = target};
    } else {
        exits_.push_back({.from = from, .open = top_, .span = span});
    }
    current_.reset();
}

BlockId GraphBuilder::here() const {
    if (!current_) {
        throw std::logic_error{"the control-flow builder has no current block"};
    }
    return *current_;
}

Block& GraphBuilder::block(BlockId id) { return graph_.get().blocks[id.index]; }

void GraphBuilder::write_begin(BlockId at, const Item& item, Span span) {
    block(at).instructions.push_back({.data = Begin{.item = item}, .span = span});
    if (const auto* local = std::get_if<LocalId>(&item)) {
        graph_.get().locals[local->index].marked = true;
    }
}

void GraphBuilder::hold(const Item& item, Span span) {
    Statement& statement = statements_.back();
    statement.items.push_back(item);
    if (statement.open == 0) {
        begin(item, span);
        return;
    }
    Region& region = regions_[statement.region];
    write_begin(region.fork, item, span);
    region.items.push_back(item);
}

void GraphBuilder::push(const Item& item) {
    if (open_regions_ == 0) {
        top_ = settled_push(top_, item);
        return;
    }
    nodes_.push_back({.below = top_, .top = item});
    top_ = static_cast<NodeId>(nodes_.size() - 1);
}

GraphBuilder::NodeId GraphBuilder::settled_push(NodeId below, const Item& item) {
    const auto [found, added] =
        settled_.try_emplace({below, item}, static_cast<NodeId>(nodes_.size()));
    if (added) {
        nodes_.push_back({.below = below, .top = item, .settled = found->second});
    }
    return found->second;
}

GraphBuilder::NodeId GraphBuilder::settle(NodeId node) {
    std::vector<NodeId> unsettled;
    NodeId at = node;
    std::optional<NodeId> found = nodes_[at].settled;
    while (!found) {
        unsettled.push_back(at);
        at = nodes_[at].below;
        found = nodes_[at].settled;
    }
    NodeId settled = *found;
    for (const NodeId waiting : unsettled | std::views::reverse) {
        // A copy: a push may move the nodes.
        const std::variant<Item, Hoisted> top = nodes_[waiting].top;
        if (const auto* item = std::get_if<Item>(&top)) {
            settled = settled_push(settled, *item);
        } else {
            for (const Item& hoisted : regions_[std::get<Hoisted>(top).region].items) {
                settled = settled_push(settled, hoisted);
            }
        }
        nodes_[waiting].settled = settled;
    }
    return settled;
}

BlockId GraphBuilder::chain(NodeId node, Span span) {
    // From the node down to the nearest that has a chain, or to the root.
    std::vector<NodeId> missing;
    NodeId at = node;
    std::optional<BlockId> found = nodes_[at].chain;
    while (!found && at != kRoot) {
        missing.push_back(at);
        at = nodes_[at].below;
        found = nodes_[at].chain;
    }
    if (!found) {
        found = new_chain_block(span);
        block(*found).terminator = ReturnTerminator{};
        nodes_[kRoot].chain = found;
    }
    BlockId target = *found;
    for (const NodeId open : missing | std::views::reverse) {
        const BlockId made = new_chain_block(span);
        block(made).instructions.push_back(
            {.data = EndScope{.item = std::get<Item>(nodes_[open].top)}, .span = span});
        block(made).terminator = Jump{.target = target};
        nodes_[open].chain = made;
        target = made;
    }
    return target;
}

BlockId GraphBuilder::new_chain_block(Span span) {
    const BlockId made = new_block(span);
    block(made).chain = true;
    block(made).terminator_span = span;
    return made;
}

void GraphBuilder::patch_exits() {
    for (const Exit& taken : exits_) {
        const BlockId target = chain(settle(taken.open), taken.span);
        block(taken.from).terminator = Jump{.target = target};
    }
    exits_.clear();
}

}  // namespace nex::analysis::flow::detail
