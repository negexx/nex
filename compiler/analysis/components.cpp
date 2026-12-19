#include "analysis/components.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

namespace {

class ComponentSearch {
public:
    explicit ComponentSearch(const Graph& graph)
        : graph_{graph}, order_(graph.size()), low_(graph.size()), open_(graph.size()) {}

    [[nodiscard]] Components run() && {
        const auto count = static_cast<std::uint32_t>(graph_.get().size());
        for (std::uint32_t root = 0; root < count; ++root) {
            if (!order_[root]) {
                search(root);
            }
        }
        return std::move(components_);
    }

private:
    struct Call {
        std::uint32_t node{};
        std::size_t next_arc{};
    };

    void enter(std::uint32_t node) {
        order_[node] = entered_;
        low_[node] = entered_;
        ++entered_;
        stack_.push_back(node);
        open_[node] = true;
        calls_.push_back(Call{.node = node, .next_arc = 0});
    }

    void search(std::uint32_t root) {
        enter(root);
        while (!calls_.empty()) {
            const auto [node, next_arc] = calls_.back();
            if (next_arc < graph_.get()[node].size()) {
                ++calls_.back().next_arc;
                const std::uint32_t to = graph_.get()[node][next_arc];
                const std::optional<std::uint32_t> entered = order_[to];
                if (!entered) {
                    enter(to);
                } else if (open_[to]) {
                    low_[node] = std::min(low_[node], *entered);
                }
                continue;
            }
            calls_.pop_back();
            if (!calls_.empty()) {
                const std::uint32_t caller = calls_.back().node;
                low_[caller] = std::min(low_[caller], low_[node]);
            }
            if (low_[node] == order_[node]) {
                close(node);
            }
        }
    }

    // The open nodes from root on are one component.
    void close(std::uint32_t root) {
        std::vector<std::uint32_t>& members = components_.emplace_back();
        for (bool last = false; !last;) {
            const std::uint32_t member = stack_.back();
            stack_.pop_back();
            open_[member] = false;
            members.push_back(member);
            last = member == root;
        }
    }

    std::reference_wrapper<const Graph> graph_;
    std::vector<std::optional<std::uint32_t>> order_;  // when the search entered the node
    std::vector<std::uint32_t> low_;
    std::vector<bool> open_;  // on the stack, in no component yet
    std::vector<std::uint32_t> stack_;
    std::vector<Call> calls_;
    Components components_;
    std::uint32_t entered_{};
};

}  // namespace

Components strongly_connected(const Graph& graph) { return ComponentSearch{graph}.run(); }

bool is_cycle(const Graph& graph, std::span<const std::uint32_t> component) {
    return component.size() > 1 ||
           std::ranges::contains(graph[component.front()], component.front());
}

}  // namespace nex::analysis::detail
