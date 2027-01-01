// A scan lists the edits, the moves and the reads of each root, compares the arguments of each call
// with one another, and lists the loans: the temporaries that wait for the other operands of the
// instruction that takes them. The holders say which of the accesses a live view of a binding
// blocks. For what no binding supplies, a walk back from each instruction that has loans, 64 loans
// at a time, finds the blocks that its loan lasts through, and the edits and moves of its roots
// there. Last, each of these is placed at the operand that contains it.
#include "analysis/ownership/loans.hpp"

#include "analysis/analysis.hpp"
#include "analysis/codes.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/loan_cover.hpp"
#include "analysis/ownership/loan_reports.hpp"
#include "analysis/ownership/loan_scan.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "analysis/storage.hpp"
#include "names/resolution.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using flow::Graph;
using flow::Instruction;
using flow::LocalId;

// ----- Which live views are of other fields -----

// By the place of the live view: whether each view that blocks its access is of a path that splits
// from that of the access. The accesses of one path are asked about together, so this takes one
// more run of the holders for each distinct field path that is refused: the counter is quadratic
// in the number of those. Without Classify::yes every path is the whole root, and nothing is run.
[[nodiscard]] std::vector<bool> apart_from_views(const Holders& holders,
                                                 std::span<const Access> accesses,
                                                 std::span<const LiveView> live) {
    std::map<PathId, std::vector<std::size_t>> by_path;
    for (std::size_t at = 0; at < live.size(); ++at) {
        const PathId path = accesses[live[at].access].path;
        if (path != PathId{}) {
            by_path[path].push_back(at);
        }
    }
    std::vector<bool> apart(live.size());
    for (const auto& [path, places] : by_path) {
        const std::vector<Access> asked =
            places |
            std::views::transform([&](std::size_t at) { return accesses[live[at].access]; }) |
            std::ranges::to<std::vector>();
        for (const std::size_t at : places) {
            apart[at] = true;
        }
        for (const LiveView& view : holders.live_at(asked, path)) {
            apart[places[view.access]] = false;
        }
    }
    return apart;
}

// ----- What outlives its owner -----

// The end of an owner's block, and the next use of a view of it.
struct Ended {
    LiveView view;
    RootId owner;
    Span end{};
    Span use{};
};

// The parts of the source where something is refused. Two of them are apart, or one is in the
// other.
class Parts {
public:
    explicit Parts(std::vector<Span> parts) : parts_{std::move(parts)} {
        std::ranges::sort(parts_, {}, &Span::begin);
        std::uint32_t last = 0;
        for (const Span part : parts_) {
            last = std::max(last, part.end);
            ends_.push_back(last);
        }
    }

    [[nodiscard]] bool contain(Span at) const {
        const auto after = std::ranges::upper_bound(parts_, at.begin, {}, &Span::begin);
        const auto before = static_cast<std::size_t>(after - parts_.begin());
        return before != 0 && ends_[before - 1] >= at.end;
    }

private:
    std::vector<Span> parts_;
    std::vector<std::uint32_t> ends_;  // the last end of a part up to each
};

// A return that uses what ended is where it is reported (reference, A view must not outlive its
// owner). Else the next use is, once for the owner, and a return after its block is not.
void keep_one_for_each_owner(const Graph& graph, const Scan& scan, std::vector<Outlived>& handed,
                             std::vector<Ended>& ended) {
    const auto span_of = [&](const Outlived& late) {
        return span_at(graph, scan.handed_at(late.handover));
    };
    const Parts lasting{handed | std::views::filter([&scan](const Outlived& late) {
                            return !scan.handovers()[late.handover].into;
                        }) |
                        std::views::transform(span_of) | std::ranges::to<std::vector>()};
    std::erase_if(ended, [&lasting](const Ended& end) { return lasting.contain(end.use); });
    std::map<RootId, Span> scopes;
    for (const Ended& end : ended) {
        scopes.emplace(end.owner, Span{.file = end.end.file,
                                       .begin = graph.locals[end.owner.index].span.begin,
                                       .end = end.end.end});
    }
    std::erase_if(handed, [&](const Outlived& late) {
        const auto scope = scopes.find(late.owner);
        return scope != scopes.end() && !contains(scope->second, span_of(late));
    });
}

// The parameter that the result is borrowed from; none for a result that is static data only.
[[nodiscard]] std::optional<LocalId> origin_of(const Graph& graph, const Analysis& analysis) {
    if (!graph.symbol) {
        return std::nullopt;
    }
    const auto found = analysis.origins.find(*graph.symbol);
    if (found == analysis.origins.end()) {
        return std::nullopt;
    }
    // self is the first of the parameters of a graph, and is not counted by an origin.
    const auto& [parameter, self] = found->second;
    const bool method = graph.locals[graph.parameters.front().index].kind == flow::LocalKind::self;
    return graph.parameters[self ? 0 : parameter + (method ? 1 : 0)];
}

}  // namespace

Loans::Loans(const Graph& graph, const Analysis& analysis, const names::Resolution& resolution,
             const GraphFacts& facts, Classify classify, FieldMoves fields)
    : graph_{graph}, analysis_{analysis}, resolution_{resolution},
      origin_{origin_of(graph, analysis)}, facts_{facts}, fields_{fields},
      roots_{graph, analysis, facts.edges, classify}, holders_{graph, roots_, facts.edges} {}

bool Loans::says_static() const noexcept {
    const std::optional<names::SymbolId> symbol = graph_.get().symbol;
    return symbol && analysis::says_static(analysis_.get(), *symbol);
}

std::vector<Loans::Other> Loans::others_of(std::span<const Handover> handovers,
                                           std::span<const Outlived> outlived) const {
    std::vector<LocalId> parameters;
    std::ranges::copy_if(
        graph_.get().parameters, std::back_inserter(parameters), [this](LocalId parameter) {
            return parameter != origin_ && roots_.is_lent(Roots::storage(parameter));
        });
    std::vector<Other> others;
    for (const Borrowed& borrowed : holders_.borrowed_from(parameters, handovers)) {
        if (!std::ranges::binary_search(outlived, borrowed.handover, {}, &Outlived::handover)) {
            others.push_back({.borrowed = borrowed, .conservative = false});
        }
    }
    if (others.empty() || roots_.classify() == Classify::no || says_static()) {
        return others;
    }
    // What `from` could not name either is wrong whatever the signature says.
    analysis::detail::StorageFacts storage{analysis_};
    std::erase_if(parameters, [this, &storage](LocalId parameter) {
        return storage.may_lend(graph_.get().locals[parameter.index].type);
    });
    const std::vector<Borrowed> never = holders_.borrowed_from(parameters, handovers);
    for (Other& other : others) {
        other.conservative =
            !std::ranges::binary_search(never, other.borrowed.handover, {}, &Borrowed::handover);
    }
    return others;
}

std::vector<Violation> Loans::conflicts() {
    Scan scan{graph_, roots_, facts_.get().reached, fields_};
    Reports reports{graph_, resolution_, roots_};
    blocked_.clear();
    late_.clear();
    const std::vector<Access> accesses = scan.take_all_accesses();
    std::vector<LiveView> live = holders_.live_at(accesses);
    const auto ends = std::ranges::stable_partition(live, [&accesses](const LiveView& view) {
        return accesses[view.access].kind != AccessKind::end;
    });
    const std::span<const LiveView> blocking{live.begin(), ends.begin()};
    const std::vector<bool> apart = apart_from_views(holders_, accesses, blocking);
    for (const auto [view, conservative] : std::views::zip(blocking, apart)) {
        reports.add(accesses[view.access], blocked_.size(), conservative);
        blocked_.push_back({.access = accesses[view.access], .holder = view.holder});
    }

    std::vector<Outlived> handed = holders_.outlived(scan.handovers());
    for (const Other& other : others_of(scan.handovers(), handed)) {
        const Handover& handover = scan.handovers()[other.borrowed.handover];
        const RootId owner = Roots::storage(other.borrowed.parameter);
        reports.add_other(span_at(graph_, scan.handed_at(other.borrowed.handover)),
                          graph_.get().temps[handover.value.index].span, owner, late_.size(),
                          other.conservative);
        late_.push_back({.owner = owner, .at = handover});
    }
    std::vector<Ended> ended;
    for (const auto [view, use] : std::views::zip(ends, holders_.next_uses(accesses, ends))) {
        const Access& end = accesses[view.access];
        ended.push_back({.view = view, .owner = end.root, .end = end.span, .use = use});
    }
    keep_one_for_each_owner(graph_, scan, handed, ended);
    for (const Outlived& late : handed) {
        const Handover& handover = scan.handovers()[late.handover];
        const Point point = scan.handed_at(late.handover);
        const Span at = span_at(graph_, point);
        const bool stored = std::holds_alternative<flow::Store>(instruction_at(graph_, point).data);
        reports.add_late(at, stored ? at : graph_.get().temps[handover.value.index].span,
                         late.owner, late_.size());
        late_.push_back({.owner = late.owner, .at = handover});
    }
    for (const Ended& end : ended) {
        reports.add_late(end.use, end.use, end.owner, late_.size());
        late_.push_back(
            {.owner = end.owner,
             .at = Blocked{.access = accesses[end.view.access], .holder = end.view.holder}});
    }

    for (const Clash& clash : scan.clashes()) {
        reports.add(clash);
    }
    const std::vector<Loan> loans = scan.loans();
    if (!loans.empty() && !scan.accesses().empty()) {
        Cover cover{facts_.get().edges, scan, roots_};
        for (std::span<const Loan> left{loans}; !left.empty();) {
            const std::size_t size = std::min(left.size(), kBatch);
            cover.run(left.first(size));
            left = left.subspan(size);
        }
        for (const Nested& nested : nested_in(graph_, scan, cover)) {
            reports.add(nested);
        }
    }
    return reports.take();
}

std::optional<LocalId> Loans::owner_of(RootId root) const {
    const Root owner = roots_.root(root);
    return roots_.is_temporary(root) ? std::nullopt : std::optional{LocalId{.index = owner.index}};
}

void Loans::drop_moved(std::vector<Violation>& violations, std::span<const Span> moved) const {
    const auto is_late = [](const Violation& violation) {
        return violation.code == analysis::detail::kOutlivedOwner;
    };
    if (moved.empty() || std::ranges::none_of(violations, is_late)) {
        return;
    }
    const std::set<std::pair<std::uint32_t, std::uint32_t>> uses{
        std::from_range, moved | std::views::transform(span_key)};
    // Where each local is read by one of them.
    std::set<std::pair<LocalId, std::uint32_t>> begins;
    for (const flow::BlockId block : facts_.get().edges.blocks) {
        for (const Instruction& instruction : graph_.get().blocks[block.index].instructions) {
            const auto* read = std::get_if<flow::Read>(&instruction.data);
            const auto* local = read != nullptr ? std::get_if<LocalId>(&read->place.root) : nullptr;
            if (local != nullptr && uses.contains(span_key(instruction.span))) {
                begins.emplace(*local, instruction.span.begin);
            }
        }
    }
    std::erase_if(violations, [&](const Violation& violation) {
        if (!is_late(violation)) {
            return false;
        }
        const Late& late = late_[*violation.live_view];
        const std::optional<LocalId> owner = owner_of(late.owner);
        const auto* handover = std::get_if<Handover>(&late.at);
        if (!owner || handover == nullptr) {
            return false;
        }
        const Span value = graph_.get().temps[handover->value.index].span;
        const auto use = begins.lower_bound({*owner, value.begin});
        return use != begins.end() && use->first == *owner && use->second < value.end;
    });
}

// Where the owner is declared or made, and where the view of it is formed.
void Loans::explain_late(Violation& violation, const Late& late) const {
    const std::optional<LocalId> owner = owner_of(late.owner);
    const std::string_view name =
        owner ? graph_.get().locals[owner->index].name : std::string_view{};
    std::optional<Span> formed;
    if (const auto* end = std::get_if<Blocked>(&late.at)) {
        const Evidence evidence = holders_.evidence(end->access, end->holder);
        formed = evidence.formed;
        violation.message = std::format(
            "{} holds a view of `{}`, which ended with its block",
            evidence.name.empty() ? "this value" : std::format("`{}`", evidence.name), name);
    } else if (const auto* handover = std::get_if<Handover>(&late.at)) {
        // What is late without the end of a block is handed over.
        formed = holders_.formed_at(*handover, late.owner);
        if (const std::optional<LocalId> into = handover->into) {
            violation.message =
                std::format("`{}` is given a view of a temporary, which ends with its statement",
                            graph_.get().locals[into->index].name);
        } else if (!owner) {
            violation.message = "a view of a temporary outlives the function";
        } else {
            violation.message = std::format("a view of `{}` outlives the function", name);
        }
    }
    if (owner) {
        violation.related.push_back({.span = graph_.get().locals[owner->index].span,
                                     .message = std::format("`{}` is declared here", name)});
    } else {
        const Root root = roots_.root(late.owner);
        violation.related.push_back({.span = root.kind == RootKind::temporary
                                                 ? graph_.get().temps[root.index].span
                                                 : graph_.get().locals[root.index].span,
                                     .message = "the temporary is made here"});
    }
    if (formed) {
        violation.related.push_back({.span = *formed, .message = "the view starts here"});
    }
    violation.live_view.reset();
}

// Which parameter the view is of and which it may be of, and where the view is formed, unless the
// caller formed it.
void Loans::explain_other(Violation& violation, const Late& late) const {
    const auto named = [this](LocalId local) { return graph_.get().locals[local.index].name; };
    const LocalId lent{.index = roots_.root(late.owner).index};
    if (origin_) {
        violation.message = std::format("the result holds a view of `{}`, but its origin is `{}`",
                                        named(lent), named(*origin_));
    } else if (says_static()) {
        violation.message =
            std::format("the result holds a view of `{}`, but its origin is `static`", named(lent));
    } else {
        violation.message = std::format(
            "the result holds a view of `{}`, but the signature gives it no origin", named(lent));
    }
    violation.related.push_back({.span = graph_.get().locals[lent.index].span,
                                 .message = std::format("`{}` is declared here", named(lent))});
    const auto* handover = std::get_if<Handover>(&late.at);
    const std::optional<Span> formed =
        handover != nullptr ? holders_.formed_at(*handover, late.owner) : std::nullopt;
    if (formed) {
        violation.related.push_back({.span = *formed, .message = "the view starts here"});
    }
    violation.live_view.reset();
}

void Loans::explain(Violation& violation) const {
    if (!violation.live_view) {
        return;
    }
    if (violation.code == analysis::detail::kOutlivedOwner) {
        explain_late(violation, late_[*violation.live_view]);
        return;
    }
    if (violation.code == analysis::detail::kOtherOrigin) {
        explain_other(violation, late_[*violation.live_view]);
        return;
    }
    const Blocked& blocked = blocked_[*violation.live_view];
    const Evidence evidence = holders_.evidence(blocked.access, blocked.holder);
    const std::string owner = name_of(graph_, roots_, blocked.access.root);
    if (blocked.access.kind == AccessKind::read) {
        violation.message = std::format("{} is read while `{}` holds an exclusive view of it",
                                        owner, evidence.name);
    } else {
        violation.message = std::format(
            "{} is {} while `{}` holds a view of it", owner,
            blocked.access.kind == AccessKind::take ? "moved" : "edited", evidence.name);
    }
    if (evidence.formed) {
        violation.related.push_back({.span = *evidence.formed, .message = "the view starts here"});
    }
    if (evidence.last) {
        violation.related.push_back(
            {.span = *evidence.last,
             .message =
                 std::format("`{}` is last used here{}", evidence.name,
                             evidence.on_later_pass ? ", on a later pass of the loop" : "")});
    } else if (evidence.binding) {
        const flow::Local& lent = graph_.get().locals[evidence.binding->index];
        violation.related.push_back(
            {.span = lent.span,
             .message =
                 std::format("the caller still has what `{}` views after the return", lent.name)});
    }
    violation.live_view.reset();
}

}  // namespace nex::analysis::ownership::detail
