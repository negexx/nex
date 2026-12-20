// The diagnostics of the resolver as they are found: which of them are retained, their order and
// what the limit keeps (ADR 0011). Internal to nex_names.
#pragma once

#include "names/missing_name.hpp"
#include "names/pending.hpp"
#include "names/resolution.hpp"
#include "support/diagnostic.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace nex::names::detail {

// A diagnostic that was a message when it was found, by its index among those. It is kept apart, so
// that the reports of names, which can be many, do not each take the room of one.
struct Formatted {
    std::uint32_t index{};
};

// A diagnostic as it was found, formatted or not.
struct Report {
    ModuleId module;
    std::uint64_t sequence{};  // the order of finding, which breaks a tie in the source order
    std::variant<Formatted, Pending> what;
};

// What ReportList::take gives.
struct Selection {
    std::vector<Report> kept;                // in diagnostic order: module, begin offset, sequence
    std::vector<Diagnostic> messages;        // what the Formatted ones of kept index
    std::size_t left_out{};                  // the retained reports that the limit leaves out
    std::optional<Location> first_left_out;  // where the first of them is
};

class ReportList {
public:
    using Reports = std::vector<Report>;

    // A diagnostic that is already a message is always retained.
    void add(ModuleId module, Diagnostic diagnostic);
    // Of the pending ones about a missing name, only the first in diagnostic order is retained for
    // each module and name, so a repeat costs the comparison with that one and no allocation.
    void add(ModuleId module, const Pending& pending);

    // Orders what is retained and takes the first limit of it (kNoDiagnosticLimit keeps all). The
    // list is empty afterwards.
    [[nodiscard]] Selection take(std::size_t limit);

    // What is retained, in the order it was first retained.
    [[nodiscard]] std::size_t size() const noexcept { return reports_.size(); }

    [[nodiscard]] Reports::const_iterator begin() const noexcept { return reports_.begin(); }

    [[nodiscard]] Reports::const_iterator end() const noexcept { return reports_.end(); }

    // The diagnostics that were messages when they were added.
    [[nodiscard]] std::span<const Diagnostic> messages() const noexcept { return messages_; }

private:
    // The report that holds each missing name of a module, by its index in reports_.
    using MissingIndex = std::map<std::pair<ModuleId, Missing>, std::size_t>;

    Reports reports_;
    std::vector<Diagnostic> messages_;
    // Behind a pointer, so that the list moves without allocating: MSVC's std::map allocates when
    // it is moved.
    std::unique_ptr<MissingIndex> missing_ = std::make_unique<MissingIndex>();
    std::uint64_t made_{};  // the reports that were added, retained or not
};

}  // namespace nex::names::detail
