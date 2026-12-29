// Which loan each edit and move is under, for what no named view supplies. Internal to
// nex_analysis.
#pragma once

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/loan_scan.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/source_map.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <queue>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis::ownership::detail {

// ----- What each loan covers -----

// Finds the innermost loan that each access is under. The state is kept from batch to batch, and
// only what a batch wrote is cleared. Each loan of a batch has one bit.
class Cover {
public:
    Cover(const Edges& edges, const Scan& scan, const Roots& roots)
        : edges_{edges}, scan_{scan}, roots_{roots}, blocks_(edges.successors.size()),
          lent_(roots.count()), under_(scan.accesses().size()),
          overlapped_(scan.accesses().size()) {}

    // At most kBatch loans, none of which starts before one of an earlier batch.
    void run(std::span<const Loan> batch);

    // By the place of the access.
    [[nodiscard]] std::span<const std::optional<Loan>> found() const noexcept { return under_; }

    // Whether some loan that the access of a field is under is of a path that does not split from
    // it.
    [[nodiscard]] bool overlapped(std::size_t at) const { return overlapped_[at]; }

private:
    struct State {
        std::uint64_t starts{};  // the loan is made in the block
        std::uint64_t ends{};    // what it is for is in the block
        std::uint64_t passed{};  // the loan goes on past the end of the block
        std::uint64_t fresh{};   // of these, the ones that are not spread yet
    };

    [[nodiscard]] State& state_of(std::uint32_t block);

    // Each loan crosses each edge once, and none goes back past where it is made.
    void spread(std::uint32_t to, std::uint64_t loans);

    // Notes the loans of each root, and gives the roots. Loans that share a set visit it once.
    [[nodiscard]] std::vector<RootId> lend(std::span<const Loan> batch);

    // Of the instructions of the block, those from the first to before the second are under some
    // loan.
    [[nodiscard]] static std::pair<std::uint32_t, std::uint32_t>
    range_of(const State& state, std::span<const Loan> batch);

    void match(std::uint32_t block, std::span<const Loan> batch);

    // Whether one of the loans that the access is under is of a path that does not split from its.
    [[nodiscard]] bool overlaps_any(std::uint64_t loans, const State& state, const Access& access,
                                    std::span<const Loan> batch) const;

    // The last of the loans that the instruction at that place in the block is under.
    [[nodiscard]] static std::optional<std::size_t> innermost(std::uint64_t loans,
                                                              const State& state, std::uint32_t at,
                                                              std::span<const Loan> batch);

    std::reference_wrapper<const Edges> edges_;
    std::reference_wrapper<const Scan> scan_;
    std::reference_wrapper<const Roots> roots_;
    std::vector<State> blocks_;           // by BlockId
    std::vector<std::uint32_t> touched_;  // the blocks whose state is not empty
    std::vector<std::uint64_t> lent_;     // by RootId: the loans of the batch that hold it
    std::vector<std::optional<Loan>> under_;
    std::vector<bool> overlapped_;  // by the place of the access
    std::priority_queue<std::uint32_t> waiting_;
};

// An access and the loan that it is under.
struct Nested {
    Access access;
    Loan loan;
    Span operand{};
    bool conservative{};
};

// By the instructions that the loans are for, whose operands are then listed once.
[[nodiscard]] std::vector<Nested> nested_in(const flow::Graph& graph, const Scan& scan,
                                            const Cover& cover);

}  // namespace nex::analysis::ownership::detail
