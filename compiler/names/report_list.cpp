#include "names/report_list.hpp"

#include "frontend/diagnostic_list.hpp"
#include "names/missing_name.hpp"
#include "names/pending.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <variant>

namespace nex::names::detail {

namespace {

// Every diagnostic of the resolver has a span.
[[nodiscard]] Location primary_of(const Report& report, std::span<const Diagnostic> messages) {
    if (const auto* pending = std::get_if<Pending>(&report.what)) {
        return pending->primary;
    }
    return messages[std::get<Formatted>(report.what).index].primary;
}

[[nodiscard]] std::uint32_t begin_offset(const Report& report,
                                         std::span<const Diagnostic> messages) noexcept {
    if (const auto* pending = std::get_if<Pending>(&report.what)) {
        return pending->primary.begin;
    }
    // A report is a Pending or Formatted; get_if cannot throw, as std::get would.
    const Formatted* formatted = std::get_if<Formatted>(&report.what);
    const Span* span =
        formatted != nullptr ? std::get_if<Span>(&messages[formatted->index].primary) : nullptr;
    return span != nullptr ? span->begin : 0;
}

}  // namespace

void ReportList::add(ModuleId module, Diagnostic diagnostic) {
    const Formatted formatted{.index = static_cast<std::uint32_t>(messages_.size())};
    messages_.push_back(std::move(diagnostic));
    reports_.push_back(Report{.module = module, .sequence = made_++, .what = formatted});
}

void ReportList::add(ModuleId module, const Pending& pending) {
    const std::uint64_t sequence = made_++;
    const std::optional<Missing> missing = missing_of(pending);
    if (!missing) {
        reports_.push_back(Report{.module = module, .sequence = sequence, .what = pending});
        return;
    }
    // A missing name is reported at its first mention in its module. The order of finding is not
    // the source order, so a mention that comes earlier in the source replaces the one retained.
    // When two have the same offset the one found first is retained, as the order of reports says.
    const auto [at, added] = missing_->try_emplace(std::pair{module, *missing}, reports_.size());
    if (added) {
        reports_.push_back(Report{.module = module, .sequence = sequence, .what = pending});
        return;
    }
    Report& retained = reports_[at->second];
    if (pending.primary.begin < begin_offset(retained, messages_)) {
        retained = Report{.module = module, .sequence = sequence, .what = pending};
    }
}

Selection ReportList::take(std::size_t limit) {
    std::ranges::sort(reports_, {}, [this](const Report& report) noexcept {
        return std::tuple{report.module, begin_offset(report, messages_), report.sequence};
    });
    Selection selected{.kept = std::move(reports_),
                       .messages = std::move(messages_),
                       .left_out = 0,
                       .first_left_out = std::nullopt};
    reports_.clear();
    messages_.clear();
    missing_->clear();
    if (limit != kNoDiagnosticLimit && selected.kept.size() > limit) {
        const auto first = selected.kept.begin() + static_cast<std::ptrdiff_t>(limit);
        selected.left_out = selected.kept.size() - limit;
        selected.first_left_out = primary_of(*first, selected.messages);
        selected.kept.erase(first, selected.kept.end());
    }
    return selected;
}

}  // namespace nex::names::detail
