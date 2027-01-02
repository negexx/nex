// The accesses and the loans of a graph: what is edited, moved, read and ended, and by which
// temporaries it is lent. Internal to nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>

namespace nex::analysis::ownership::detail {

// A temporary, from where it is made to the instruction that takes it with other operands.
struct Loan {
    flow::TempId value;
    Point from;
    Point to;
};

// Two arguments of one call with one root, of which one edits.
struct Clash {
    Span first{};
    Span second{};
    // The second itself where it edits, else the read of the root that it is made of.
    Span access{};
    RootId root;
    Point call;
    bool conservative{};
};

// The field paths of the arguments of one root that are passed already.
struct Passed {
    std::set<PathId> exact;
    std::set<PathId> through;  // each with the paths that it is part of
};

[[nodiscard]] constexpr bool contains(Span outer, Span inner) noexcept {
    return outer.begin <= inner.begin && inner.end <= outer.end;
}

[[nodiscard]] const flow::Instruction& instruction_at(const flow::Graph& graph, Point point);

// ----- The accesses and the loans -----

class Scan {
public:
    Scan(const flow::Graph& graph, Roots& roots, const std::vector<bool>& reached,
         FieldMoves fields);

    // The edits and the moves, by block, and in order in each.
    [[nodiscard]] std::span<const Access> accesses() const noexcept { return accesses_; }

    // The same, with the reads of the locals and the ends of those that end with a block. The
    // reads and the ends are kept no longer, so it is asked for once.
    [[nodiscard]] std::vector<Access> take_all_accesses();

    // The place of the first access of the block, which the next block's follows.
    [[nodiscard]] std::size_t first_of(std::uint32_t block) const { return first_[block]; }

    // Those that start later in the source come later, and so the inner ones after the outer.
    [[nodiscard]] std::vector<Loan> loans() const;

    [[nodiscard]] std::span<const Clash> clashes() const noexcept { return clashes_; }

    // What is given to a binding, to the result and through a view of what the caller lends, by a
    // call that may store it there too.
    [[nodiscard]] std::span<const Handover> handovers() const noexcept { return handovers_; }

    // Where the handover at that place is.
    [[nodiscard]] Point handed_at(std::size_t at) const { return handed_at_[at]; }

    [[nodiscard]] Point made_at(flow::TempId temp) const { return made_[temp.index]; }

private:
    void note_made(std::uint32_t block);

    // The bindings of one pattern name separate parts of what is matched, and nothing else is done
    // between the first and the last of them. So the first that is lent to edit stands for all: the
    // others edit nothing more, and what is matched is not lent to the reads of their payloads
    // (ADR 0056, row 16a).
    void read(std::uint32_t block);

    // Whether it gives a binding its loan to edit.
    [[nodiscard]] bool lends_to_edit(const flow::Instruction& instruction) const;

    // The loan of what is matched, of a payload that the instruction reads, or gives to a binding.
    [[nodiscard]] std::optional<flow::TempId>
    matched_by(const flow::Instruction& instruction) const;

    // What the temporary holds, less what a named view supplies.
    template <class Visit> void each_hold(flow::TempId temp, Visit visit) const;

    // In one block, only a loan that something is done under counts.
    void lend(flow::TempId temp, Point to);

    void note_access(const flow::Instruction& instruction, Point point);
    void note_store(const flow::Store& store, Span span, Point point);
    void note_init(const flow::Init& init, Point point);

    void hand_over(flow::TempId value, std::optional<flow::LocalId> into, Point point,
                   bool returned = false);

    // A read of a range of a ViewMut is one of the binding that the ViewMut is in, at its name. The
    // range is a ViewMut too, which borrows that binding to edit whatever is done with it.
    void note_range_read(const flow::Read& read, flow::TempId range, Point point);

    // Any other read of a temporary is of what was read, or borrowed to edit, as it was made.
    void note_read(const flow::Read& read, Span span, Point point);

    // What a `match edit` borrows is read by its tests. Where an arm is lent a payload of it, that
    // is an edit of its own (form).
    void note_matched(const flow::Read& read, Point point);

    // A binding or a result that is given a ViewMut of an owner edits it, where the ViewMut is
    // formed. One that a call gives was formed for the call, which is the edit. A binding that is
    // lent to edit does so too, where what is matched is read.
    void form(flow::TempId value, HoldSet of, Point point);

    void edit(flow::TempId temp, Point point, Span span);

    // Finds the first argument before each one that it conflicts with.
    void compare(const flow::CallInstr& call, Point point);

    // What the arguments of one root before another one hold of it.
    struct Before {
        std::optional<flow::TempId> any;
        std::optional<flow::TempId> editing;
        Passed all;
        Passed edited;
    };

    [[nodiscard]] static bool edits(const flow::Argument& argument) noexcept {
        return argument.mode == flow::ArgumentMode::edit;
    }

    [[nodiscard]] std::optional<Clash> clash_of(const flow::Argument& argument,
                                                const std::map<RootId, Before>& before,
                                                Point point) const;

    void note_before(const flow::Argument& argument, std::map<RootId, Before>& before) const;

    [[nodiscard]] Span span_of(flow::TempId temp) const {
        return graph_.get().temps[temp.index].span;
    }

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<Roots> roots_;
    MoveRules rules_;
    std::vector<Access> accesses_;
    std::vector<Access> reads_;  // and the ends
    std::vector<Handover> handovers_;
    std::vector<Point> handed_at_;    // by handover
    std::vector<std::size_t> first_;  // by block, and one more: the place of its first access
    std::vector<Loan> loans_;
    std::vector<Clash> clashes_;
    std::vector<Point> made_;  // by TempId: where it is made
};

}  // namespace nex::analysis::ownership::detail
