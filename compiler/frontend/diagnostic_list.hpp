// The diagnostics of one file as they are found, bounded (slice 3, step 14c): the first `limit` of
// them in ascending order of begin offset are kept, an earlier offer first on an equal offset, and
// the others are only counted. The lexer and the parser offer theirs to one list, so they share the
// limit, and a lexical diagnostic comes before a syntax one at the same offset.
#pragma once

#include "frontend/syntax_codes.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace nex {

// The most lexical and syntax diagnostics that lex and parse keep when the caller names no limit.
inline constexpr std::size_t kDefaultMaxDiagnostics = 1000;

// The limit that keeps every diagnostic.
inline constexpr std::size_t kNoDiagnosticLimit = 0;

class DiagnosticList {
public:
    explicit DiagnosticList(std::size_t limit) : limit_{limit} {}

    // Whether the diagnostic whose primary span is `at` is one of the first `limit` so far. When
    // it is, the caller builds it and gives it to add() before the next admit(). When it is not, it
    // is counted here and the caller builds nothing, so nothing is allocated for it. One at an
    // earlier offset than the last one kept takes its place: that one was built, and is dropped.
    [[nodiscard]] bool admit(Span at) {
        if (limit_ == kNoDiagnosticLimit || kept_.size() < limit_) {
            return true;
        }
        if (places_.empty()) {
            rank_the_kept();
        }
        ++left_out_;
        const Place& last = places_.front();
        if (at.begin >= last.begin) {
            if (left_out_ == 1 || at.begin < first_left_out_.begin) {
                first_left_out_ = at;
            }
            return false;
        }
        // Every one left out so far comes after every one kept, so the one that goes now is the
        // first of them.
        first_left_out_ = span_of(kept_[last.slot]);
        return true;
    }

    // Keeps the diagnostic that admit() just accepted.
    void add(Diagnostic diagnostic) {
        if (places_.empty()) {
            kept_.push_back(std::move(diagnostic));
            return;
        }
        // The list is full: the new one takes the slot of the last one.
        std::ranges::pop_heap(places_);
        Place& place = places_.back();
        place.begin = begin_offset(diagnostic);
        place.offer = offers_++;
        kept_[place.slot] = std::move(diagnostic);
        std::ranges::push_heap(places_);
    }

    // Puts the list in ascending order of begin offset, equal offsets in the order of the offers.
    // A list that left some out is put in that order by take().
    void sort_by_offset() {
        if (places_.empty()) {
            std::ranges::stable_sort(kept_, {}, begin_offset);
        }
    }

    // The diagnostics kept. When some were left out they are in offset order and one NX0105 note
    // follows them, at the first one left out; otherwise they are as offered, or as sorted.
    [[nodiscard]] std::vector<Diagnostic> take() && {
        if (left_out_ == 0) {
            // The result outlives the run, so a short list keeps none of the room that growth
            // left. A long one keeps it: the copy that trims it would hold the list twice.
            if (kept_.size() <= kLongestTrimmedList) {
                kept_.shrink_to_fit();
            }
            return std::move(kept_);
        }
        std::ranges::sort(places_);
        std::vector<Diagnostic> ordered;
        ordered.reserve(places_.size() + 1);
        for (const Place& place : places_) {
            ordered.push_back(std::move(kept_[place.slot]));
        }
        ordered.push_back(Diagnostic{
            .code = kErrorsNotReported,
            .severity = Severity::note,
            .message = left_out_ == 1
                           ? std::string{"1 further error was not reported"}
                           : std::format("{} further errors were not reported", left_out_),
            .primary = first_left_out_,
            .related = {},
            .help = std::nullopt,
        });
        return ordered;
    }

private:
    // The longest list that take() copies to trim it. The copy is about 9 MiB at most.
    static constexpr std::size_t kLongestTrimmedList = 65536;

    // Where a kept diagnostic stands in the order: its begin offset, then the number of its offer.
    // slot is where it is in kept_.
    struct Place {
        std::uint32_t begin{};
        std::uint64_t offer{};
        std::size_t slot{};

        friend auto operator<=>(const Place&, const Place&) = default;
    };

    // Makes the max heap of the places of a full list, so that the last one is at the front and is
    // replaced in logarithmic time, whatever order the offers come in.
    void rank_the_kept() {
        places_.reserve(kept_.size());
        for (const Diagnostic& diagnostic : kept_) {
            places_.push_back(Place{
                .begin = begin_offset(diagnostic), .offer = offers_++, .slot = places_.size()});
        }
        std::ranges::make_heap(places_);
    }

    // Every diagnostic of the lexer and of the parser has a span.
    [[nodiscard]] static constexpr Span span_of(const Diagnostic& diagnostic) noexcept {
        const Span* span = std::get_if<Span>(&diagnostic.primary);
        return span != nullptr ? *span : Span{};
    }

    [[nodiscard]] static constexpr std::uint32_t
    begin_offset(const Diagnostic& diagnostic) noexcept {
        return span_of(diagnostic).begin;
    }

    std::size_t limit_;
    std::vector<Diagnostic> kept_;
    // Empty until a diagnostic is offered to a full list, so a file under the limit pays nothing.
    std::vector<Place> places_;
    std::uint64_t offers_ = 0;
    std::uint64_t left_out_ = 0;
    Span first_left_out_{};
};

}  // namespace nex
