#include "names/generic_scope.hpp"

#include "names/resolution.hpp"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::names::detail {

TypeScope GenericScopes::open(TypeScope outer, std::vector<GenericName> declared) {
    if (declared.empty()) {
        return outer;
    }
    Frame frame{.parent = outer.frame, .declared = {}, .index = {}};
    frame.declared.reserve(declared.size());
    frame.index.reserve(declared.size());
    for (GenericName& written : declared) {
        frame.declared.push_back(written.symbol);
        frame.index.push_back(Entry{.name = std::move(written.name), .symbol = written.symbol});
    }
    // By name, the later of equal names last, and then only that one is kept.
    std::ranges::stable_sort(frame.index, {}, &Entry::name);
    auto kept = frame.index.begin();
    for (auto at = frame.index.begin(); at != frame.index.end(); ++at) {
        if (std::next(at) != frame.index.end() && std::next(at)->name == at->name) {
            continue;
        }
        if (kept != at) {
            *kept = std::move(*at);
        }
        ++kept;
    }
    frame.index.erase(kept, frame.index.end());
    work_.entries += frame.index.size();
    ++work_.frames;
    frames_.push_back(std::move(frame));
    return TypeScope{.frame =
                         GenericFrameId{.index = static_cast<std::uint32_t>(frames_.size() - 1)}};
}

std::optional<SymbolId> GenericScopes::find(const TypeScope& scope,
                                            std::string_view name) const noexcept {
    ++work_.lookups;
    std::optional<GenericFrameId> at = scope.frame;
    while (at) {
        const Frame& frame = frames_[at->index];
        std::size_t low = 0;
        std::size_t high = frame.index.size();
        while (low < high) {
            const std::size_t middle = low + ((high - low) / 2);
            const Entry& entry = frame.index[middle];
            ++work_.probes;
            const std::strong_ordering order = std::string_view{entry.name} <=> name;
            if (std::is_eq(order)) {
                return entry.symbol;
            }
            if (std::is_lt(order)) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        at = frame.parent;
    }
    return std::nullopt;
}

std::vector<SymbolId> GenericScopes::declared(const TypeScope& scope) const {
    std::vector<const Frame*> chain;
    for (std::optional<GenericFrameId> at = scope.frame; at; at = frames_[at->index].parent) {
        chain.push_back(&frames_[at->index]);
    }
    std::vector<SymbolId> all;
    for (const Frame* frame : chain | std::views::reverse) {
        std::ranges::copy(frame->declared, std::back_inserter(all));
    }
    return all;
}

}  // namespace nex::names::detail
