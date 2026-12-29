#include "analysis/ownership/loan_reports.hpp"

#include "analysis/codes.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/holders.hpp"
#include "analysis/ownership/loan_cover.hpp"
#include "analysis/ownership/loan_scan.hpp"
#include "analysis/ownership/roots.hpp"
#include "analysis/ownership/walk.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {

namespace {

using flow::Graph;

// Of two reports of one access, the one with the lower rank stays (ADR 0019).
[[nodiscard]] int rank_of(DiagnosticCode code) {
    constexpr std::array kOrder{
        analysis::detail::kViewedOwner,      analysis::detail::kUseAfterMove,
        analysis::detail::kOutlivedOwner,    analysis::detail::kOtherOrigin,
        analysis::detail::kReadUnderViewMut, analysis::detail::kConflictingAccess};
    return static_cast<int>(std::ranges::find(kOrder, code) - kOrder.begin());
}

}  // namespace

std::string name_of(const Graph& graph, const Roots& roots, RootId id) {
    const Root root = roots.root(id);
    if (root.kind == RootKind::local && !graph.locals[root.index].name.empty()) {
        return std::format("`{}`", graph.locals[root.index].name);
    }
    return "this value";
}

void Reports::add(const Access& blocked, std::size_t at, bool conservative) {
    found_.push_back({.violation = {.code = blocked.kind == AccessKind::read
                                                ? analysis::detail::kReadUnderViewMut
                                                : analysis::detail::kViewedOwner,
                                    .at = blocked.span,
                                    .message = {},
                                    .related = {},
                                    .conservative = conservative,
                                    .live_view = at},
                      .root = blocked.root});
}

void Reports::add_late(Span span, Span access, RootId owner, std::size_t at) {
    found_.push_back({.violation = {.code = analysis::detail::kOutlivedOwner,
                                    .at = span,
                                    .message = {},
                                    .related = {},
                                    .access = access,
                                    .live_view = at},
                      .root = owner});
}

void Reports::add_other(Span span, Span access, RootId owner, std::size_t at, bool conservative) {
    found_.push_back({.violation = {.code = analysis::detail::kOtherOrigin,
                                    .at = span,
                                    .message = {},
                                    .related = {},
                                    .access = access,
                                    .conservative = conservative,
                                    .live_view = at},
                      .root = owner});
}

void Reports::add(const Clash& clash) {
    found_.push_back(
        {.violation = {.code = analysis::detail::kConflictingAccess,
                       .at = clash.second,
                       .message = std::format("two arguments of {} use {}, and one of them may "
                                              "change it",
                                              callee_at(clash.call).value_or("a call"),
                                              name_of(graph_, roots_, clash.root)),
                       .related = {{.span = clash.first, .message = "the other argument is here"}},
                       .access = clash.access,
                       .conservative = clash.conservative},
         .root = clash.root});
}

void Reports::add(const Nested& nested) {
    const Access& access = nested.access;
    const std::optional<std::string> callee = callee_at(nested.loan.to);
    // A take argument itself is one of two arguments of the call, and a field is judged as an
    // argument is (ADR 0019). A move inside an operand is a use of a value that is gone when
    // the instruction needs it.
    const bool takes_operands = callee || std::holds_alternative<flow::Aggregate>(
                                              instruction_at(graph_, nested.loan.to).data);
    const bool argument = takes_operands && span_key(nested.operand) == span_key(access.span);
    const bool takes = access.kind == AccessKind::take;
    const std::string_view done = takes ? "moved" : "edited";
    Violation violation{.code = takes && !argument ? analysis::detail::kUseAfterMove
                                                   : analysis::detail::kConflictingAccess,
                        .at = nested.operand,
                        .message = std::format("{} is {} while it is lent",
                                               name_of(graph_, roots_, access.root), done),
                        .related = {{.span = graph_.get().temps[nested.loan.value.index].span,
                                     .message = callee ? std::format("lent here, to {}", *callee)
                                                       : std::string{"lent here"}}},
                        .access = access.span,
                        .conservative = nested.conservative};
    if (span_key(nested.operand) != span_key(access.span)) {
        violation.related.push_back({.span = access.span, .message = std::format("{} here", done)});
    }
    found_.push_back({.violation = std::move(violation), .root = access.root});
}

std::vector<Violation> Reports::take() {
    std::ranges::stable_sort(found_, {},
                             [](const Report& report) { return rank_of(report.violation.code); });
    keep_one_for_each([](const Report& report) {
        return span_key(report.violation.access.value_or(report.violation.at));
    });
    drop_old_values();
    keep_one_for_each([](const Report& report) {
        return std::tuple{span_key(report.violation.at), report.violation.code, report.root};
    });
    std::vector<Violation> violations;
    std::ranges::move(found_ | std::views::transform(&Report::violation),
                      std::back_inserter(violations));
    return violations;
}

template <class Key> void Reports::keep_one_for_each(Key key) {
    std::ranges::stable_sort(found_, {}, key);
    for (const auto group : found_ | std::views::chunk_by([&key](const Report& a, const Report& b) {
                                return key(a) == key(b);
                            })) {
        group.front().violation.conservative = std::ranges::all_of(
            group, [](const Report& report) { return report.violation.conservative; });
    }
    const auto repeated = std::ranges::unique(found_, {}, key);
    found_.erase(repeated.begin(), repeated.end());
}

void Reports::drop_old_values() {
    std::set<std::uint32_t> edits;
    for (const Report& report : found_) {
        if (report.violation.code == analysis::detail::kViewedOwner) {
            edits.insert(report.violation.at.begin);
        }
    }
    std::erase_if(found_, [&edits](const Report& report) {
        return report.violation.code == analysis::detail::kReadUnderViewMut &&
               edits.contains(report.violation.at.begin);
    });
}

std::optional<std::string> Reports::callee_at(Point point) const {
    const auto* call = std::get_if<flow::CallInstr>(&instruction_at(graph_, point).data);
    if (call == nullptr) {
        return std::nullopt;
    }
    const flow::Callee& callee = graph_.get().callees[call->callee.index];
    return std::format("`{}`", callee_name(callee, resolution_.get()));
}

}  // namespace nex::analysis::ownership::detail
