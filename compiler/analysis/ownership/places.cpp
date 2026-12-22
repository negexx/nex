#include "analysis/ownership/places.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/moves.hpp"
#include "frontend/syntax.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using analysis::detail::kMoveOfBorrowed;
using analysis::detail::kPartialMove;
using flow::LocalId;
using flow::ProjectionKind;
using flow::TempId;

[[nodiscard]] Violation violation(DiagnosticCode code, Span at, std::string message) {
    return {.code = code, .at = at, .message = std::move(message), .related = {}};
}

}  // namespace

MoveRules::MoveRules(const flow::Graph& graph) : graph_{graph}, borrowed_(graph.temps.size()) {
    for (const flow::Block& block : graph.blocks) {
        for (const flow::Instruction& instruction : block.instructions) {
            const auto* read = std::get_if<flow::Read>(&instruction.data);
            if (read != nullptr && is_loan(read->result)) {
                borrowed_[read->result.index] = std::cref(read->place);
            }
        }
    }
}

std::optional<Violation> MoveRules::rejected(const flow::Read& read, Span at) const {
    if (read.access != flow::Access::move) {
        return std::nullopt;
    }
    const flow::Root& root = read.place.root;
    if (!read.place.projections.empty()) {
        switch (read.place.projections.back().kind) {
            case ProjectionKind::element:
                return violation(kMoveOfBorrowed, at,
                                 "an element cannot be moved out of its array or buffer");
            case ProjectionKind::field:
            case ProjectionKind::open_field:
                return violation(kPartialMove, at, "a field cannot be moved out of its value");
            case ProjectionKind::payload:
                break;
        }
        if (read.pattern) {
            return violation(kPartialMove, at,
                             "a pattern cannot move out a payload that is not `Copy`");
        }
        if (is_loan(root)) {
            return violation(kPartialMove, at,
                             "a payload cannot be moved out of a value that is only borrowed here");
        }
        // ? and catch take the payload of a value that they consume.
        return std::nullopt;
    }
    if (is_lent(root)) {
        const flow::Local& local = graph_.get().locals[std::get<LocalId>(root).index];
        return violation(
            kMoveOfBorrowed, at,
            std::format("`{}` is lent to this function, so it cannot be moved", local.name));
    }
    if (is_loan(root)) {
        return violation(code_of_loan(root), at,
                         "a borrowed value cannot be moved out of its place");
    }
    return std::nullopt;
}

bool MoveRules::is_loan(const flow::Root& root) const {
    const auto* temp = std::get_if<TempId>(&root);
    return temp != nullptr && graph_.get().temps[temp->index].kind == flow::TempKind::loan;
}

bool MoveRules::is_lent(const flow::Root& root) const {
    const auto* id = std::get_if<LocalId>(&root);
    if (id == nullptr) {
        return false;
    }
    const flow::Local& local = graph_.get().locals[id->index];
    return (local.kind == flow::LocalKind::parameter || local.kind == flow::LocalKind::self) &&
           local.mode != AccessMode::take;
}

// A loan is defined before it is borrowed from, so this ends.
DiagnosticCode MoveRules::code_of_loan(flow::Root root) const {
    while (const auto* temp = std::get_if<TempId>(&root)) {
        const auto& place = borrowed_[temp->index];
        if (!place) {
            return kPartialMove;
        }
        if (!place->get().projections.empty()) {
            return place->get().projections.back().kind == ProjectionKind::element ? kMoveOfBorrowed
                                                                                   : kPartialMove;
        }
        root = place->get().root;
    }
    return is_lent(root) ? kMoveOfBorrowed : kPartialMove;
}

namespace {

constexpr std::string_view kViewArray{"an array cannot hold views unless it is static data"};
constexpr std::string_view kStaysPut{
    "a view holder is bound only from its struct literal, and is not moved, passed or stored"};

class HeldViews {
public:
    HeldViews(const flow::Graph& graph, ViewTypes views)
        : graph_{graph}, views_{views}, literal_(graph.temps.size()), reads_(graph.temps.size()) {
        for (const flow::Block& block : graph.blocks) {
            for (const flow::Instruction& instruction : block.instructions) {
                if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
                    reads_[read->result.index] = std::cref(*read);
                } else if (const auto* made = std::get_if<flow::Aggregate>(&instruction.data)) {
                    literal_[made->result.index] = made->kind == flow::AggregateKind::structure;
                }
            }
        }
    }

    void check(const flow::Instruction& instruction) {
        if (const auto* made = std::get_if<flow::Aggregate>(&instruction.data)) {
            check(*made, instruction.span);
        } else if (const auto* init = std::get_if<flow::Init>(&instruction.data)) {
            check(*init);
        } else if (const auto* store = std::get_if<flow::Store>(&instruction.data)) {
            if (is_holder(store->value)) {
                refuse(instruction.span, kStaysPut);
            }
        } else if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
            for (const flow::Argument& argument : call->arguments) {
                refuse_holder(argument.value);
            }
        }
    }

    [[nodiscard]] std::vector<Violation> take() { return std::move(found_); }

private:
    [[nodiscard]] TypeRef type_of(TempId id) const { return graph_.get().temps[id.index].type; }

    [[nodiscard]] bool is_holder(TempId id) const { return views_.holder(type_of(id)); }

    void refuse(Span at, std::string_view why) {
        found_.push_back(violation(analysis::detail::kHeldView, at, std::string{why}));
    }

    void refuse_holder(TempId id) {
        if (is_holder(id)) {
            refuse(graph_.get().temps[id.index].span, kStaysPut);
        }
    }

    // An array of views is refused as that, and not for each holder in it.
    void check(const flow::Aggregate& made, Span at) {
        if (made.kind == flow::AggregateKind::array &&
            views_.array_of_views(type_of(made.result))) {
            refuse(at, kViewArray);
            return;
        }
        for (const flow::Part& part : made.parts) {
            refuse_holder(part.value);
        }
    }

    // A match or catch hands its value on through a local of its own, which is judged where it is
    // bound. So only a binding that an arm names is refused on the way there.
    void check(const flow::Init& init) {
        if (!init.value || !is_holder(*init.value)) {
            return;
        }
        const flow::LocalKind kind = graph_.get().locals[init.local.index].kind;
        if (kind == flow::LocalKind::join) {
            const auto& read = reads_[init.value->index];
            if (read && read->get().place.projections.empty() && is_named(read->get().place.root)) {
                refuse_holder(*init.value);
            }
        } else if (kind != flow::LocalKind::binding || !literal_[init.value->index]) {
            refuse_holder(*init.value);
        }
    }

    // Whether the root is a local that the source names.
    [[nodiscard]] bool is_named(const flow::Root& root) const {
        const auto* id = std::get_if<LocalId>(&root);
        return id != nullptr && !graph_.get().locals[id->index].name.empty();
    }

    std::reference_wrapper<const flow::Graph> graph_;
    ViewTypes views_;
    std::vector<bool> literal_;  // by TempId: a struct literal made it
    // By TempId: the read that defines it.
    std::vector<std::optional<std::reference_wrapper<const flow::Read>>> reads_;
    std::vector<Violation> found_;
};

}  // namespace

std::vector<Violation> held_views(const flow::Graph& graph, ViewTypes views,
                                  const std::vector<bool>& reached) {
    HeldViews held{graph, views};
    for (std::size_t block = 0; block < graph.blocks.size(); ++block) {
        if (reached[block]) {
            for (const flow::Instruction& instruction : graph.blocks[block].instructions) {
                held.check(instruction);
            }
        }
    }
    return held.take();
}

}  // namespace nex::analysis::ownership::detail
