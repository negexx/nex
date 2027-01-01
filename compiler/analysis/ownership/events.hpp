// What happens to each local and owned temporary of a graph, in block order: the one scan that the
// analyses of what a value holds share. The scan also finds what may not be moved or held where it
// stands (places.hpp): such a move is a use and moves nothing. Internal to nex_analysis and to
// nex_lower, whose drop flags follow the same events.
#pragma once

#include "analysis/flow/graph.hpp"
#include "analysis/ownership/findings.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/walk.hpp"
#include "support/rows.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace nex::analysis::ownership::detail {

// What one point does to one value: it uses it, then moves it, then initialises the whole of it, or
// begins or ends its storage.
struct ValueEvent {
    Point point;
    bool uses{};
    bool moves{};
    bool initialises{};
    bool begins{};
    bool ends{};
};

// Whether the read moves the payload out of its place, as ? and catch do.
[[nodiscard]] bool is_payload_move(const flow::Read& read) noexcept;

// The events of each local, then of each owned temporary, then of each field of a local that the
// body moves (ADR 0055), in the blocks that are reached. A value that is no owned temporary is Copy
// or a loan, and is never moved. A field has the events of what is done to it, to a part of it or
// to the whole of its local; the move of it is none of the local's. The graph must outlive them.
class ValueEvents {
public:
    ValueEvents(const flow::Graph& graph, const std::vector<bool>& reached, FieldMoves fields,
                std::optional<ViewTypes> views);

    // By the slot of each value.
    [[nodiscard]] const Rows<ValueEvent>& all() const noexcept { return events_; }

    // The fields that have events, whose slots are the last ones, in this order.
    [[nodiscard]] std::span<const MovedField> fields() const noexcept { return fields_; }

    // What is refused where it stands, in source order. A ? takes the success and the error in one
    // place, which counts once, and a move that may not be made (NX0210, NX0211) comes before a
    // view that is held there.
    [[nodiscard]] std::vector<Violation> rejected() const;

private:
    // A temporary that is not owned is not followed.
    [[nodiscard]] static constexpr bool followed(flow::LocalId /*local*/) noexcept { return true; }

    [[nodiscard]] bool followed(flow::TempId temp) const {
        return graph_.get().temps[temp.index].owned;
    }

    [[nodiscard]] static constexpr std::size_t slot(flow::LocalId local) noexcept {
        return local.index;
    }

    [[nodiscard]] std::size_t slot(flow::TempId temp) const noexcept {
        return graph_.get().locals.size() + temp.index;
    }

    // The event of the value at the point, which is its last one or new.
    [[nodiscard]] ValueEvent& event_in(std::size_t slot, Point point);

    void read(std::uint32_t block);
    void read(const flow::Instruction& instruction, Point point);
    void read(const flow::Unpack& unpack, Point point);

    // Finds the fields that are moved, before any event, as an event of a field may come first.
    void find_fields(const std::vector<bool>& reached);

    void note_fields(const flow::Instruction& instruction, Point point);

    // What is done at the place: to the field that its first step names, else to each of the local.
    void mark_fields(const flow::Place& place, Point point, bool ValueEvent::* what);

    // To each moved field of the local.
    void mark_fields(flow::LocalId local, Point point, bool ValueEvent::* what);

    [[nodiscard]] std::size_t field_slot(std::size_t field) const noexcept {
        return graph_.get().locals.size() + graph_.get().temps.size() + field;
    }

    void mark(auto value, Point point, bool ValueEvent::* what) {
        if (followed(value)) {
            event_in(slot(value), point).*what = true;
        }
    }

    void mark_all(const auto& values, Point point, bool ValueEvent::* what) {
        for (const auto value : values) {
            mark(value, point, what);
        }
    }

    void mark_item(const flow::Item& item, Point point, bool ValueEvent::* what) {
        std::visit([this, point, what](auto value) { mark(value, point, what); }, item);
    }

    std::reference_wrapper<const flow::Graph> graph_;
    MoveRules rules_;
    // What is found, in block order, and by value: its last one and one in found_, or 0.
    std::vector<std::pair<std::uint32_t, ValueEvent>> found_;
    std::vector<std::size_t> last_;
    std::vector<MovedField> fields_;
    // The place in fields_ of each, by its local and name.
    std::map<std::pair<std::uint32_t, std::string_view>, std::size_t> field_named_;
    // By LocalId: the places in fields_ of its fields. Empty where the body moves no field.
    std::vector<std::vector<std::size_t>> fields_of_;
    Rows<ValueEvent> events_;
    std::vector<Violation> rejected_;
    std::vector<flow::TempId> consumed_;  // by the instruction that is read
};

}  // namespace nex::analysis::ownership::detail
