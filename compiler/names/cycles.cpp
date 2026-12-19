#include "names/cycles.hpp"

#include "frontend/syntax.hpp"
#include "names/context.hpp"
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace nex::names::detail {

namespace {

// An import of a package module, seen from the module that writes it.
struct Arc {
    std::uint32_t to{};
    DeclId import;
};

// The arcs of each module in source order, by ModuleId::index, which is also path order.
using Graph = std::vector<std::vector<Arc>>;

[[nodiscard]] Graph graph_of(const Context& context) {
    Graph graph(context.result.modules.size());
    for (const DependencyEdge& edge : context.result.edges) {
        // std.fs is no module of the package.
        if (const std::optional<ModuleId> to = symbol(context.result, edge.to).module) {
            graph[edge.from.index].push_back(Arc{.to = to->index, .import = edge.import});
        }
    }
    return graph;
}

// The strongly connected components of a graph: Tarjan's algorithm with its own stack of calls.
class ComponentSearch {
public:
    explicit ComponentSearch(const Graph& graph)
        : graph_{graph}, order_(graph.size()), low_(graph.size()), component_of_(graph.size()) {
        for (std::uint32_t node = 0; node < graph.size(); ++node) {
            if (!order_[node]) {
                search(node);
            }
        }
    }

    // The members of each component.
    [[nodiscard]] const std::vector<std::vector<std::uint32_t>>& components() const noexcept {
        return components_;
    }

    // The index in components() of the component of each node. The search has put every node in a
    // component, so no entry is empty once the constructor has returned.
    [[nodiscard]] const std::vector<std::optional<std::uint32_t>>& component_of() const noexcept {
        return component_of_;
    }

private:
    // A node that the search is in, with when it entered it.
    struct Call {
        std::uint32_t node{};
        std::uint32_t order{};
        std::size_t next_arc{};
    };

    void enter(std::uint32_t node) {
        order_[node] = entered_;
        low_[node] = entered_;
        open_.push_back(node);
        calls_.push_back(Call{.node = node, .order = entered_, .next_arc = 0});
        ++entered_;
    }

    void search(std::uint32_t root) {
        enter(root);
        while (!calls_.empty()) {
            const auto [node, order, next_arc] = calls_.back();
            if (next_arc < graph_.get()[node].size()) {
                ++calls_.back().next_arc;
                const std::uint32_t to = graph_.get()[node][next_arc].to;
                const std::optional<std::uint32_t> entered = order_[to];
                if (!entered) {
                    enter(to);
                } else if (!component_of_[to]) {
                    // Entered and in no component yet: it is still open.
                    low_[node] = std::min(low_[node], *entered);
                }
                continue;
            }
            calls_.pop_back();
            if (!calls_.empty()) {
                const std::uint32_t caller = calls_.back().node;
                low_[caller] = std::min(low_[caller], low_[node]);
            }
            if (low_[node] == order) {
                close(node);
            }
        }
    }

    // The open nodes from root on are one component.
    void close(std::uint32_t root) {
        const auto index = static_cast<std::uint32_t>(components_.size());
        std::vector<std::uint32_t>& members = components_.emplace_back();
        while (true) {
            const std::uint32_t member = open_.back();
            open_.pop_back();
            component_of_[member] = index;
            members.push_back(member);
            if (member == root) {
                return;
            }
        }
    }

    std::reference_wrapper<const Graph> graph_;
    std::vector<std::optional<std::uint32_t>> order_;  // when the search entered the node
    std::vector<std::uint32_t> low_;
    std::vector<std::optional<std::uint32_t>> component_of_;
    std::vector<std::uint32_t> open_;
    std::vector<Call> calls_;
    std::vector<std::vector<std::uint32_t>> components_;
    std::uint32_t entered_{};
};

[[nodiscard]] bool imports_itself(const Graph& graph, std::uint32_t node) {
    return std::ranges::contains(graph[node], node, &Arc::to);
}

// The graph with every arc turned around, without the imports.
[[nodiscard]] std::vector<std::vector<std::uint32_t>> importers_of(const Graph& graph) {
    std::vector<std::vector<std::uint32_t>> importers(graph.size());
    for (std::uint32_t from = 0; from < graph.size(); ++from) {
        for (const Arc& arc : graph[from]) {
            importers[arc.to].push_back(from);
        }
    }
    return importers;
}

[[nodiscard]] Span import_span(const Context& context, std::uint32_t module, DeclId import) {
    const ModuleId id{.index = module};
    return span_in(context, id, tree(context, id).decl(import).span);
}

// What the report of every component reads.
struct CycleSearch {
    Graph graph;
    std::vector<std::vector<std::uint32_t>> importers;
    std::vector<std::optional<std::uint32_t>> component_of;
    // The number of arcs from a module to the reported module of its component, once measure has
    // reached it.
    std::vector<std::optional<std::uint32_t>> distance;
};

// Sets the distance of every module of the component of last: a breadth-first search against the
// arcs.
void measure(CycleSearch& search, std::uint32_t last) {
    // A module to go on from, with its distance.
    struct Queued {
        std::uint32_t node{};
        std::uint32_t distance{};
    };

    search.distance[last] = 0U;
    std::vector<Queued> queue{Queued{.node = last, .distance = 0}};
    for (std::size_t at = 0; at < queue.size(); ++at) {
        const auto [node, distance] = queue[at];
        for (const std::uint32_t from : search.importers[node]) {
            if (search.component_of[from] == search.component_of[last] && !search.distance[from]) {
                search.distance[from] = distance + 1;
                queue.push_back(Queued{.node = from, .distance = distance + 1});
            }
        }
    }
}

// NX0304 for one component: in its module whose path sorts last, at the import that starts the
// shortest cycle through that module.
void report_cycle(Context& context, CycleSearch& search, std::span<const std::uint32_t> component) {
    const std::uint32_t last = std::ranges::max(component);
    measure(search, last);
    const auto inside = [&search, last](const Arc& arc) {
        return search.component_of[arc.to] == search.component_of[last];
    };
    const auto distance_after = [&search](const Arc& arc) { return *search.distance[arc.to]; };
    const auto path_of = [&context](std::uint32_t module) -> const std::string& {
        return context.result.modules[module].path;
    };

    // The module imports one of its component, so the view is not empty. Of the nearest targets,
    // min_element gives the first in source order.
    auto starts = search.graph[last] | std::views::filter(inside);
    const Arc start = *std::ranges::min_element(starts, {}, distance_after);

    std::string message =
        std::format("import cycle: `{}` -> `{}`", path_of(last), path_of(start.to));
    std::vector<RelatedLocation> related;
    std::uint32_t at = start.to;
    while (at != last) {
        const auto next = std::ranges::find_if(search.graph[at], [&](const Arc& arc) {
            return inside(arc) && distance_after(arc) + 1 == *search.distance[at];
        });
        related.push_back(RelatedLocation{.span = import_span(context, at, next->import),
                                          .message = "the cycle continues here"});
        at = next->to;
        std::format_to(std::back_inserter(message), " -> `{}`", path_of(at));
    }
    report(context, ModuleId{.index = last},
           error(kImportCycle, std::move(message), import_span(context, last, start.import),
                 std::move(related)));
}

}  // namespace

void report_cycles(Context& context) {
    CycleSearch search{
        .graph = graph_of(context), .importers = {}, .component_of = {}, .distance = {}};
    const ComponentSearch found{search.graph};
    search.importers = importers_of(search.graph);
    search.component_of = found.component_of();
    search.distance.assign(search.graph.size(), std::nullopt);
    for (const std::vector<std::uint32_t>& component : found.components()) {
        if (component.size() > 1 || imports_itself(search.graph, component.front())) {
            report_cycle(context, search, component);
        }
    }
}

}  // namespace nex::names::detail
