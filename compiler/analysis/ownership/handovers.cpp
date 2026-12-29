#include "analysis/ownership/handovers.hpp"

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/spread_order.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/rows.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {
namespace {

using flow::LocalId;

// ----- What is handed over to what lasts longer -----

// Spreads the owners along the edges between the holders, kBatch at a time. Each has one bit, in
// the order in which they begin.
class Spreading {
public:
    // With the holder of each handover.
    Spreading(const HolderGraph& nodes, const Roots& roots, std::span<const Handover> handovers,
              std::span<const std::optional<std::uint32_t>> handed)
        : holders_{nodes.holders}, roots_{roots}, handovers_{handovers}, known_(holders_.size()),
          fresh_(holders_.size()), found_(handovers.size()) {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> leading;
        for (std::uint32_t at = 0; at < holders_.size(); ++at) {
            for (const std::uint32_t from : nodes.from[at]) {
                leading.emplace_back(from, at);
            }
        }
        into_ = {holders_.size(), leading};
        std::vector<std::pair<std::uint32_t, std::size_t>> taking;
        for (std::size_t at = 0; at < handovers.size(); ++at) {
            if (const std::optional<std::uint32_t> holder = handed[at]) {
                taking.emplace_back(*holder, at);
            }
        }
        handed_ = {holders_.size(), taking};
        order_ = SpreadOrder{holders_.size(), [](std::uint32_t) { return true; },
                             [this](std::uint32_t at, const auto& visit) {
                                 std::ranges::for_each(into_[at], visit);
                             }};
    }

    [[nodiscard]] std::vector<Outlived> run() {
        const std::vector<Formed> formed = formed_views();
        std::vector<Formed> batch;
        for (const auto views : formed | std::views::chunk_by([](const Formed& a, const Formed& b) {
                                    return a.owner == b.owner;
                                })) {
            if (owners_.size() == kBatch) {
                spread(batch);
                batch.clear();
            }
            owners_.push_back(views.front().owner);
            std::ranges::copy(views, std::back_inserter(batch));
        }
        spread(batch);
        std::vector<Outlived> outlived;
        for (std::size_t at = 0; at < found_.size(); ++at) {
            if (const std::optional<RootId> owner = found_[at]) {
                outlived.push_back({.handover = at, .owner = *owner});
            }
        }
        return outlived;
    }

private:
    // An owner, and a holder where a view of it is formed.
    struct Formed {
        RootId owner;
        std::uint32_t holder{};
    };

    // Of the owners that end before something that is handed a value, in the order of their begins.
    [[nodiscard]] std::vector<Formed> formed_views() const {
        const bool lasting = std::ranges::any_of(
            handovers_, [](const Handover& handover) { return !handover.into; });
        std::vector<Formed> formed;
        for (std::uint32_t at = 0; at < holders_.size(); ++at) {
            for (const Hold& hold : roots_.get().holds(holders_[at].formed)) {
                // What a parameter or a binding views comes along the edges.
                const bool carried = roots_.get().root(hold.root).kind == RootKind::opaque;
                const bool ends = roots_.get().is_temporary(hold.root) ||
                                  (lasting && !roots_.get().is_lent(hold.root));
                if (ends && !carried && !hold.reborrowed) {
                    formed.push_back({.owner = hold.root, .holder = at});
                }
            }
        }
        std::ranges::sort(formed, {}, [this](const Formed& view) {
            return std::tuple{roots_.get().begins(view.owner), view.owner, view.holder};
        });
        return formed;
    }

    // The temporaries of the batch that end before the binding does.
    [[nodiscard]] std::uint64_t ending_before(LocalId binding) const {
        const auto begins = [this](RootId id) { return roots_.get().begins(id); };
        const auto later =
            std::ranges::upper_bound(owners_, begins(Roots::storage(binding)), {}, begins);
        const auto first = static_cast<std::size_t>(later - owners_.begin());
        return first == kBatch ? 0 : temporaries_ & (~std::uint64_t{0} << first);
    }

    void arrive(std::uint32_t holder, std::uint64_t owners) {
        // What is refused is not held.
        if (holders_[holder].binding) {
            owners &= ~ending_before(std::get<LocalId>(holders_[holder].of));
        }
        const std::uint64_t added = owners & ~known_[holder];
        if (added == 0) {
            return;
        }
        if (known_[holder] == 0) {
            reached_.push_back(holder);
        }
        if (fresh_[holder] == 0) {
            order_.push(holder);
        }
        known_[holder] |= added;
        fresh_[holder] |= added;
    }

    void spread(std::span<const Formed> batch) {
        temporaries_ = 0;
        for (std::size_t at = 0; at < owners_.size(); ++at) {
            temporaries_ |= roots_.get().is_temporary(owners_[at]) ? bit_of(at) : 0;
        }
        std::size_t owner = 0;
        for (const Formed& view : batch) {
            while (owners_[owner] != view.owner) {
                ++owner;
            }
            arrive(view.holder, bit_of(owner));
        }
        while (!order_.empty()) {
            const std::uint32_t holder = order_.pop();
            const std::uint64_t owners = std::exchange(fresh_[holder], 0);
            for (const std::uint32_t next : into_[holder]) {
                arrive(next, owners);
            }
        }
        for (const std::uint32_t holder : reached_) {
            hand_over(handed_[holder], std::exchange(known_[holder], 0));
        }
        reached_.clear();
        owners_.clear();
    }

    void hand_over(std::span<const std::size_t> handovers, std::uint64_t owners) {
        for (const std::size_t at : handovers) {
            const std::optional<LocalId> into = handovers_[at].into;
            const std::uint64_t ended = into ? owners & ending_before(*into) : owners;
            if (ended != 0 && !found_[at]) {
                found_[at] = owners_[static_cast<std::size_t>(std::countr_zero(ended))];
            }
        }
    }

    std::span<const Holder> holders_;
    std::reference_wrapper<const Roots> roots_;
    std::span<const Handover> handovers_;
    Rows<std::uint32_t> into_;                  // by holder: those that hold what it does
    Rows<std::size_t> handed_;                  // by holder: where its value is handed over
    std::vector<std::uint64_t> known_;          // by holder: the owners of the batch
    std::vector<std::uint64_t> fresh_;          // by holder: what is not spread yet
    std::vector<std::optional<RootId>> found_;  // by handover
    std::vector<std::uint32_t> reached_;
    SpreadOrder order_;           // made once the edges are
    std::vector<RootId> owners_;  // of the batch, in the order of their begins
    std::uint64_t temporaries_{};
};

}  // namespace

std::vector<Outlived> spread_owners(const HolderGraph& nodes, const Roots& roots,
                                    std::span<const Handover> handovers,
                                    std::span<const std::optional<std::uint32_t>> handed) {
    return Spreading{nodes, roots, handovers, handed}.run();
}

}  // namespace nex::analysis::ownership::detail
