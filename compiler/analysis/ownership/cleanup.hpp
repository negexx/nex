// The cleanup plan of a graph (slice 9 spec, Approach; reference, Cleanup order): what is dropped
// where a scope ends or a value is stored, in which order, and whether it is known to be held
// there. It is asked of a graph that verifies and that the ownership check accepts. nex check does
// not make one.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/places.hpp"
#include "analysis/ownership/walk.hpp"
#include "names/resolution.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::analysis::ownership {

using detail::Point;

// Whether there is a value to drop: on every path to the point, on none, or on some. A value that
// was never made on a path is not held on it.
enum class Held : std::uint8_t { held, empty, maybe };

// A field that is dropped by itself, as a field of its value was moved (ADR 0055).
struct PlannedField {
    names::SymbolId symbol;
    Held held{};  // while the whole value is held; never empty

    friend bool operator==(const PlannedField&, const PlannedField&) = default;
};

// The drops of one value by its fields follow each other, the last declared first.
struct PlannedDrop {
    flow::Item item;
    Held held{};  // of the whole value, which is tested first; never empty
    std::optional<PlannedField> field = std::nullopt;  // none where the whole is dropped as one

    friend bool operator==(const PlannedDrop&, const PlannedDrop&) = default;
};

// What has a drop flag: a value, or a field of one.
struct Flagged {
    flow::Item item;
    std::optional<names::SymbolId> field = std::nullopt;

    friend bool operator==(const Flagged&, const Flagged&) = default;
    friend auto operator<=>(const Flagged&, const Flagged&) = default;
};

struct CleanupField {
    names::SymbolId symbol;
    std::string_view name;
};

// Which types have cleanup (reference, Partial moves): a Vec, a String, a File, a struct with a
// drop block, and a type that holds one by value. A view holds nothing, and neither does a bare
// type parameter: the graph of a generic body is not lowered. It refers to the resolution and the
// analysis, which must outlive it. What is found of a type is kept, and every walk is iterative.
class CleanupTypes {
public:
    CleanupTypes(const names::Resolution& resolution, const Analysis& analysis);

    [[nodiscard]] bool needs(TypeRef type);

    // The fields of a struct that have cleanup, as declared. Of an instance of a generic struct,
    // which has no IR, all of them.
    [[nodiscard]] std::vector<CleanupField> fields_of(TypeRef type);

private:
    // The types that a value of the type holds by value, over the parameters of a declaration as
    // it is written, and the type arguments that it holds.
    [[nodiscard]] std::vector<TypeRef> held_by(TypeRef type) const;

    std::reference_wrapper<const Analysis> analysis_;
    // By struct and enum: the types of its fields or payloads, as declared.
    std::map<names::SymbolId, std::vector<TypeRef>> members_;
    // By struct: its fields and their types, as declared.
    std::map<names::SymbolId, std::vector<std::pair<CleanupField, TypeRef>>> fields_;
    std::map<TypeRef, bool> answers_;
};

// The drops of one graph. Only values with cleanup are in it. A read parameter and $ret are never
// dropped, and an edit parameter only where it is stored to.
class CleanupPlan {
public:
    // What is dropped just before the end of a scope at that point, in order; nothing at any other
    // point. It may name items whose scope ends later: they are empty afterwards.
    [[nodiscard]] std::span<const PlannedDrop> before(Point point) const noexcept;
    // What a store to the whole of a local replaces, once its right side is consumed. Empty for a
    // local with no cleanup and at any other point. A store to a part, or through a loan, has no
    // answer here.
    [[nodiscard]] Held old_value(Point point) const noexcept;
    // What a store drops field by field: to a local of which a field may be moved out, or to such a
    // field, where it may be empty. Each is dropped as before() says, and none may be left. None
    // for any other store: a whole local is then as old_value says, and a part is always held.
    [[nodiscard]] std::optional<std::span<const PlannedDrop>>
    replaced_fields(Point point) const noexcept;

    // Each value and field that a drop or a store finds maybe held, and so needs a flag, each once:
    // the locals, then the temporaries, both by ID, then the fields.
    [[nodiscard]] std::span<const Flagged> flagged() const noexcept { return flagged_; }

private:
    friend CleanupPlan plan_cleanup(const flow::Graph& graph, CleanupTypes& types,
                                    detail::FieldMoves fields);

    // The drops before the scope end at a point, by their place in drops_.
    struct Ending {
        Point point;
        std::size_t first{};
        std::size_t size{};
    };

    std::vector<Ending> endings_;  // by block, then by place in it
    std::vector<PlannedDrop> drops_;
    std::vector<std::pair<Point, Held>> stores_;  // by block, then by place in it
    std::vector<Ending> replaced_;                // the same, for what is dropped field by field
    std::vector<Flagged> flagged_;
};

// A drop order that differs from the order of the scope ends is found within the statement that
// they end: linear in the graph up to a logarithm, and one bit for each value and each block that
// it may be held in.
[[nodiscard]] CleanupPlan plan_cleanup(const flow::Graph& graph, CleanupTypes& types,
                                       detail::FieldMoves fields);

}  // namespace nex::analysis::ownership
