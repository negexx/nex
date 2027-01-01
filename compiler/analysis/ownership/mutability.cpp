// A temporary that is a loan stands for the place that it borrows, so each rule follows loans back
// to a local or to a value that no place holds. What a place allows is one of three things: its
// storage may be changed; the ViewMut that it holds may be passed on; or, for a range of a ViewMut,
// which is a part of it, only what is done with it in place.
#include "analysis/ownership/mutability.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/flow/mentions.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "frontend/syntax.hpp"
#include "support/source_map.hpp"

#include <algorithm>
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

using flow::Access;
using flow::LocalId;
using flow::LocalKind;
using flow::Place;
using flow::ProjectionKind;
using flow::TempId;
using flow::TempKind;

constexpr std::string_view kTemporary{"a temporary value or a constant cannot be changed"};
constexpr std::string_view kShared{"nothing can be changed through a `View` or a `str`"};
constexpr std::string_view kDropped{"`self` cannot be changed as a whole in its `drop` block"};
constexpr std::string_view kPart{
    "a part of a `ViewMut` can only be an `edit` argument, or be read, written or measured in place"};

// Why something is refused, or none where it is allowed.
using Refusal = std::optional<std::string>;

[[nodiscard]] Refusal refused(std::string_view why) { return std::string{why}; }

// What is done with a part of a ViewMut: something that is allowed, and something that is not.
struct Uses {
    bool allowed{};
    bool other{};
};

class Checker {
public:
    Checker(const flow::Graph& graph, const Analysis& analysis, const GraphFacts& facts)
        : graph_{graph}, analysis_{analysis}, reads_(graph.temps.size()),
          ranges_(graph.temps.size()), uses_(graph.temps.size()), reached_{facts.reached},
          joined_(graph.locals.size()) {
        for (std::size_t block = 0; block < graph.blocks.size(); ++block) {
            for (const flow::Instruction& instruction : graph.blocks[block].instructions) {
                const auto* init = std::get_if<flow::Init>(&instruction.data);
                // What an arm that is reached gives to a join.
                if (init != nullptr && init->value && reached_.get()[block] &&
                    graph.locals[init->local.index].kind == LocalKind::join) {
                    joined_[init->local.index].push_back(*init->value);
                }
                if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
                    reads_[read->result.index] = read;
                } else if (const auto* range = std::get_if<flow::Subview>(&instruction.data)) {
                    ranges_[range->result.index] = range;
                }
            }
        }
    }

    // Whether what is stored at the place may be changed.
    [[nodiscard]] bool may_change(const Place& place) const { return !storage(place); }

    [[nodiscard]] std::vector<Violation> run() {
        const std::vector<flow::Block>& blocks = graph_.get().blocks;
        for (std::size_t block = 0; block < blocks.size(); ++block) {
            if (!reached_.get()[block]) {
                continue;
            }
            for (const flow::Instruction& instruction : blocks[block].instructions) {
                check(instruction);
                note_uses(instruction);
            }
            if (const auto* test = std::get_if<flow::CaseTest>(&blocks[block].terminator)) {
                note_place(graph_.get().case_subjects[test->subject].place);
            }
        }
        report_parts();
        const auto at = [](const Violation& violation) { return span_key(violation.at); };
        std::ranges::stable_sort(found_, {}, at);
        const auto repeated = std::ranges::unique(found_, {}, at);
        found_.erase(repeated.begin(), repeated.end());
        return std::move(found_);
    }

private:
    // ----- The graph -----

    [[nodiscard]] const flow::Temp& temp(TempId id) const { return graph_.get().temps[id.index]; }

    [[nodiscard]] const flow::Local& local(LocalId id) const {
        return graph_.get().locals[id.index];
    }

    [[nodiscard]] TypeKind kind_of(TypeRef type) const {
        return analysis_.get().types.get(type).kind;
    }

    [[nodiscard]] bool is_shared(TypeRef type) const { return is_shared_view(kind_of(type)); }

    // Whether it is a view, or an Option or a Result of one at any depth.
    [[nodiscard]] bool may_view(TypeRef type) const {
        while (kind_of(type) == TypeKind::option || kind_of(type) == TypeKind::result) {
            type = analysis_.get().types.argument(type, 0);
        }
        return is_shared(type) || kind_of(type) == TypeKind::view_mut;
    }

    // The read that made a loan.
    [[nodiscard]] const flow::Read* loan(TempId id) const {
        return temp(id).kind == TempKind::loan ? reads_[id.index] : nullptr;
    }

    // Whether the temporary is a range of a ViewMut.
    [[nodiscard]] bool is_part(TempId id) const {
        const flow::Subview* range = ranges_[id.index];
        return range != nullptr && kind_of(temp(range->base).type) == TypeKind::view_mut;
    }

    // The part that the temporary is, or borrows the whole of.
    [[nodiscard]] std::optional<TempId> part_of(TempId id) const {
        if (const flow::Read* read = loan(id); read != nullptr && read->place.projections.empty()) {
            if (const auto* root = std::get_if<TempId>(&read->place.root)) {
                id = *root;
            }
        }
        return is_part(id) ? std::optional{id} : std::nullopt;
    }

    // The type of what is at the place, where the graph and the declarations say it.
    [[nodiscard]] std::optional<TypeRef> type_of(const Place& place) const {
        if (place.projections.empty()) {
            const auto* root = std::get_if<LocalId>(&place.root);
            return root != nullptr ? local(*root).type : temp(std::get<TempId>(place.root)).type;
        }
        const flow::Projection& last = place.projections.back();
        // An element is the first projection, on the temporary that holds the elements. Those of a
        // `str` are bytes, which its type does not name.
        if (last.kind == ProjectionKind::element) {
            const auto* base = std::get_if<TempId>(&place.root);
            if (base == nullptr || analysis_.get().types.arity(temp(*base).type) == 0) {
                return std::nullopt;
            }
            return analysis_.get().types.argument(temp(*base).type, 0);
        }
        if (last.kind != ProjectionKind::field || !last.symbol) {
            return std::nullopt;
        }
        return analysis_.get().declared[last.symbol->index];
    }

    // ----- What a place allows -----

    [[nodiscard]] Refusal storage_of_local(LocalId id) const {
        const flow::Local& at = local(id);
        switch (at.kind) {
            case LocalKind::binding:
                if (at.reassignable) {
                    return std::nullopt;
                }
                return std::format("`{}` is not a `var` binding, so it cannot be changed", at.name);
            case LocalKind::parameter:
            case LocalKind::self:
                if (at.mode == AccessMode::edit || at.mode == AccessMode::take) {
                    return std::nullopt;
                }
                return std::format("`{}` is a `read` parameter, so it cannot be changed", at.name);
            case LocalKind::lent:
                if (at.mode == AccessMode::edit) {
                    return std::nullopt;
                }
                return std::format(
                    "`{}` is lent by its pattern to be read, so it cannot be changed", at.name);
            case LocalKind::join:
            case LocalKind::counter:
            case LocalKind::scrutinee:
            case LocalKind::result:
                break;
        }
        return refused(kTemporary);
    }

    // Whether what is stored at the place may be changed.
    [[nodiscard]] Refusal storage(Place place) const {
        bool whole = true;  // the place is all of its root, through each loan
        for (;;) {
            whole = whole && place.projections.empty();
            if (through_element(place)) {
                const TempId base = std::get<TempId>(place.root);
                if (is_shared(temp(base).type)) {
                    return refused(kShared);
                }
                // The elements of a ViewMut are what it holds, not where it is kept.
                if (kind_of(temp(base).type) == TypeKind::view_mut) {
                    return held({.root = base, .projections = {}});
                }
                place = {.root = base, .projections = {}};
            }
            if (const auto* root = std::get_if<LocalId>(&place.root)) {
                if (whole && flow::is_dropped_self(graph_, place.root)) {
                    return refused(kDropped);
                }
                return storage_of_local(*root);
            }
            const TempId id = std::get<TempId>(place.root);
            if (const flow::Read* read = loan(id)) {
                place = read->place;
            } else if (ranges_[id.index] != nullptr && !is_part(id)) {
                place = {.root = ranges_[id.index]->base, .projections = {}};
            } else {
                return refused(is_part(id) ? kPart : kTemporary);
            }
        }
    }

    // Whether the ViewMut at the place is one that holds its own exclusive view, which may be
    // written through and passed on: that of an edit or take parameter, or of a binding.
    [[nodiscard]] Refusal held(Place place) const {
        for (;;) {
            if (through_element(place)) {
                const TempId base = std::get<TempId>(place.root);
                if (is_shared(temp(base).type)) {
                    return refused(kShared);
                }
                place = {.root = base, .projections = {}};
                continue;
            }
            if (const auto* root = std::get_if<LocalId>(&place.root)) {
                const bool binding = local(*root).kind == LocalKind::binding;
                return binding ? std::nullopt : storage_of_local(*root);
            }
            const TempId id = std::get<TempId>(place.root);
            if (const flow::Read* read = loan(id)) {
                place = read->place;
            } else if (is_part(id)) {
                place = {.root = ranges_[id.index]->base, .projections = {}};
            } else if (ranges_[id.index] != nullptr) {
                return std::nullopt;  // formed of an owner, and judged where it is formed
            } else {
                return refused(kTemporary);
            }
        }
    }

    // Whether the temporary holds a value of its own, as a call returns it.
    [[nodiscard]] bool is_value(TempId id) const {
        while (const flow::Read* read = loan(id)) {
            if (!read->place.projections.empty()) {
                return false;
            }
            const auto* root = std::get_if<TempId>(&read->place.root);
            if (root == nullptr) {
                return local(std::get<LocalId>(read->place.root)).kind == LocalKind::join;
            }
            id = *root;
        }
        return temp(id).kind == TempKind::value;
    }

    // Whether the place is a join, as of a match, to which every arm gives a ViewMut that it forms,
    // or a join of such arms. Each is judged where it is formed. A call result is none.
    [[nodiscard]] bool joins_formed(const Place& place) const {
        const auto* first = std::get_if<LocalId>(&place.root);
        if (first == nullptr || !place.projections.empty() ||
            local(*first).kind != LocalKind::join) {
            return false;
        }
        std::vector<LocalId> waiting{*first};
        while (!waiting.empty()) {
            const LocalId join = waiting.back();
            waiting.pop_back();
            for (const TempId value : joined_[join.index]) {
                const flow::Read* read = reads_[value.index];
                if (ranges_[value.index] != nullptr ||
                    (read != nullptr && read->access == Access::view_edit)) {
                    continue;
                }
                // A match as an arm gives what its own join holds.
                if (read == nullptr || read->access != Access::move ||
                    !read->place.projections.empty()) {
                    return false;
                }
                const auto* inner = std::get_if<LocalId>(&read->place.root);
                if (inner == nullptr || local(*inner).kind != LocalKind::join) {
                    return false;
                }
                waiting.push_back(*inner);
            }
        }
        return true;
    }

    // Whether a ViewMut may be formed of what is at the place.
    [[nodiscard]] Refusal formable(const Place& place) const {
        const std::optional<TypeRef> type = type_of(place);
        if (type && is_shared(*type)) {
            return refused(kShared);
        }
        if (type && kind_of(*type) == TypeKind::view_mut) {
            return held(place);
        }
        return storage(place);
    }

    // ----- The instructions -----

    void refuse(Span at, Refusal why) {
        if (why) {
            found_.push_back({.code = analysis::detail::kImmutablePlace,
                              .at = at,
                              .message = std::move(*why),
                              .related = {}});
        }
    }

    // An argument for an edit parameter, the receiver of an edit fn included. A ViewMut that is
    // formed for it is judged where it is formed.
    [[nodiscard]] Refusal editable(TempId argument) const {
        const flow::Read* read = loan(argument);
        if (read == nullptr) {
            return ranges_[argument.index] != nullptr ? std::nullopt : refused(kTemporary);
        }
        if (read->access == Access::view_edit) {
            return std::nullopt;
        }
        if (const std::optional<TempId> part = part_of(argument)) {
            // Of a ViewMut that is held, or that no place holds. A part of a part is refused as
            // that, so it is not judged again here.
            const TempId base = ranges_[part->index]->base;
            if (part_of(base) || is_value(base)) {
                return std::nullopt;
            }
            return held({.root = base, .projections = {}});
        }
        const std::optional<TypeRef> type = type_of(read->place);
        if (type && kind_of(*type) == TypeKind::view_mut) {
            return joins_formed(read->place) ? std::nullopt : held(read->place);
        }
        return storage(read->place);
    }

    void check(const flow::Instruction& instruction) {
        if (const auto* store = std::get_if<flow::Store>(&instruction.data)) {
            check(*store, instruction.span);
        } else if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
            for (const flow::Argument& argument : call->arguments) {
                if (argument.mode == flow::ArgumentMode::edit) {
                    // The argument's own place in the source is that of its temporary.
                    refuse(temp(argument.value).span, editable(argument.value));
                }
            }
        } else if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
            if (read->access == Access::view_edit) {
                refuse(instruction.span, formable(read->place));
            } else if (read->matched) {
                refuse(instruction.span, editable(read->result));
            }
        } else if (const auto* range = std::get_if<flow::Subview>(&instruction.data);
                   range != nullptr && kind_of(temp(range->result).type) == TypeKind::view_mut &&
                   !is_part(range->result)) {
            // A range that is a ViewMut of what is none forms one.
            refuse(instruction.span, formable({.root = range->base, .projections = {}}));
        }
    }

    void check(const flow::Store& store, Span at) {
        const auto* root = std::get_if<LocalId>(&store.place.root);
        if (root != nullptr && local(*root).kind == LocalKind::counter) {
            return;  // the step of a loop, which the program does not write
        }
        if (root != nullptr && store.place.projections.empty()) {
            const flow::Local& to = local(*root);
            // What is matched would hold a view that nothing gave it by name.
            if (to.kind == LocalKind::lent && to.mode == AccessMode::edit && may_view(to.type)) {
                refuse(at, std::format("`{}` is lent by its pattern and holds a view, so it cannot "
                                       "be assigned",
                                       to.name));
                return;
            }
            // What the caller lent is written through, not replaced.
            if (to.mode == AccessMode::edit && kind_of(to.type) == TypeKind::view_mut) {
                refuse(at, std::format("`{}` is lent to this function, so it cannot be assigned",
                                       to.name));
                return;
            }
        }
        refuse(at, storage(store.place));
    }

    // ----- The parts of a ViewMut -----

    // An element of a part, read or written in place.
    void note_place(const Place& place) {
        const auto* root = std::get_if<TempId>(&place.root);
        if (root == nullptr) {
            return;
        }
        if (const std::optional<TempId> part = part_of(*root)) {
            Uses& of = uses_[part->index];
            (through_element(place) ? of.allowed : of.other) = true;
        }
    }

    void note_uses(const flow::Instruction& instruction) {
        if (const auto* read = std::get_if<flow::Read>(&instruction.data)) {
            // A borrow of the whole of a part is judged by what is done with the loan.
            const bool alias =
                read->place.projections.empty() &&
                (read->access == Access::borrow_read || read->access == Access::borrow_edit);
            if (!alias) {
                note_place(read->place);
            }
            return;
        }
        if (const auto* store = std::get_if<flow::Store>(&instruction.data)) {
            note_place(store->place);
            note(store->value, false);
            return;
        }
        if (const auto* length = std::get_if<flow::Len>(&instruction.data)) {
            note(length->base, true);
            return;
        }
        if (const auto* call = std::get_if<flow::CallInstr>(&instruction.data)) {
            for (const flow::Argument& argument : call->arguments) {
                note(argument.value, argument.mode == flow::ArgumentMode::edit ||
                                         argument.mode == flow::ArgumentMode::open);
            }
            return;
        }
        for (const TempId used : flow::detail::mentions_of(instruction).read) {
            note(used, false);
        }
    }

    void note(TempId used, bool allowed) {
        if (const std::optional<TempId> part = part_of(used)) {
            Uses& of = uses_[part->index];
            (allowed ? of.allowed : of.other) = true;
        }
    }

    // A part is allowed where all that is done with it is, and something is: one that is only named
    // stands at none of the allowed sites.
    void report_parts() {
        const std::vector<flow::Block>& blocks = graph_.get().blocks;
        for (std::size_t block = 0; block < blocks.size(); ++block) {
            if (!reached_.get()[block]) {
                continue;
            }
            for (const flow::Instruction& instruction : blocks[block].instructions) {
                const auto* range = std::get_if<flow::Subview>(&instruction.data);
                if (range == nullptr || !is_part(range->result)) {
                    continue;
                }
                const Uses of = uses_[range->result.index];
                if (of.other || !of.allowed) {
                    refuse(instruction.span, refused(kPart));
                }
            }
        }
    }

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<const Analysis> analysis_;
    std::vector<const flow::Read*> reads_;      // by TempId: the read that defines it
    std::vector<const flow::Subview*> ranges_;  // by TempId: the range that defines it
    std::vector<Uses> uses_;                    // by TempId of a part
    std::reference_wrapper<const std::vector<bool>> reached_;  // by block
    std::vector<std::vector<TempId>> joined_;  // by LocalId of a join: what is given to it
    std::vector<Violation> found_;
};

}  // namespace

std::vector<Violation> check_mutability(const flow::Graph& graph, const Analysis& analysis,
                                        const GraphFacts& facts) {
    return Checker{graph, analysis, facts}.run();
}

void suggest_replace(const flow::Graph& graph, const Analysis& analysis, const GraphFacts& facts,
                     ViewTypes views, std::vector<Violation>& found) {
    std::optional<Checker> checker;  // made only where a move asks, as it reads the whole graph
    for (Violation& violation : found) {
        const flow::Read* read = violation.replaceable;
        if (read == nullptr || views.holds_view(graph.temps[read->result.index].type)) {
            continue;
        }
        if (!checker) {
            checker.emplace(graph, analysis, facts);
        }
        if (checker->may_change(read->place)) {
            violation.help = "`replace` takes the value out and leaves another in its place";
        }
    }
}

}  // namespace nex::analysis::ownership::detail
