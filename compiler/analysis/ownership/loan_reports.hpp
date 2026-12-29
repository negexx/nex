// What the loans of a graph report, one for each access, in source order. Internal to
// nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/loan_cover.hpp"
#include "analysis/ownership/loan_scan.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace nex::analysis::ownership::detail {

// ----- What is reported -----

[[nodiscard]] std::string name_of(const flow::Graph& graph, const Roots& roots, RootId id);

class Reports {
public:
    Reports(const flow::Graph& graph, const names::Resolution& resolution, const Roots& roots)
        : graph_{graph}, resolution_{resolution}, roots_{roots} {}

    // An access that a live view blocks, by its place among them.
    void add(const Access& blocked, std::size_t at, bool conservative);

    // A view that outlives its owner, by its place among them.
    void add_late(Span span, Span access, RootId owner, std::size_t at);

    // A returned view of another parameter than the origin, by its place among those.
    void add_other(Span span, Span access, RootId owner, std::size_t at, bool conservative);

    void add(const Clash& clash);

    void add(const Nested& nested);

    // In source order, one for each access, the first in rank and then the first that was added,
    // and one for the accesses of one root that are reported alike. What stands for several is
    // conservative only if each of them is.
    [[nodiscard]] std::vector<Violation> take();

private:
    struct Report {
        Violation violation;
        RootId root;
    };

    template <class Key> void keep_one_for_each(Key key);

    // A compound assignment reads the old value and writes the new one, which is one access. Its
    // place starts where the assignment does, as that of no other read does.
    void drop_old_values();

    // The name of what is called there; none for another instruction.
    [[nodiscard]] std::optional<std::string> callee_at(Point point) const;

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<const names::Resolution> resolution_;
    std::reference_wrapper<const Roots> roots_;
    std::vector<Report> found_;
};

}  // namespace nex::analysis::ownership::detail
