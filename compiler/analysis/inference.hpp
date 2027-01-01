// The state of generic inference: the calls under way, with what each has bound and what its
// arguments gave, and what waits for a use around it to be solved. The steps of a call and the
// filling of what it solves are of the walk (generics.cpp). Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/bindings.hpp"
#include "analysis/context.hpp"
#include "analysis/persistent_arrays.hpp"
#include "analysis/work.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

// Checks a case that was typed again with the type that its use has solved, and fills its parts.
// With no expression, what no fill has reached in a generic use is finished as deferred.
struct FillWork {
    std::optional<ExprId> expr;
    TypeRef target;
    ViewSite site{ViewSite::none};
    // The reports before the case was typed again, or before the generic use; with the latter, the
    // expressions recorded before it.
    std::size_t reports{};
    std::size_t records{};
    bool rejoin{};  // the expression is an array literal that is typed again from its parts
    // Of the net that runs again after handlers are typed again: what was reported when they were
    // typed first, which is kept unless it is reported again, and the reports before they were.
    std::vector<Report> held;
    std::size_t held_from{};
};

// What the arguments that have a type of their own and the expected result give, found once for
// each set of them: a call costs no more for long types.
struct Solution {
    ArrayRef state;                         // what they bind
    std::vector<std::uint32_t> mismatched;  // the positions of the arguments that do not fit
    bool expected_refused{};                // the result cannot be of the expected type
};

// What a solution is found for: the function, and what the call gives it before the literals.
struct SolutionKey {
    names::SymbolId callee;
    std::uint32_t variant{};  // of GenericSignature
    ArrayRef state;           // what is bound before the arguments: what the receiver gives
    std::optional<TypeRef> expected;
    // The position and type of each argument that has a type of its own and fixes a parameter.
    std::vector<std::pair<std::uint32_t, TypeRef>> arguments;

    friend auto operator<=>(const SolutionKey&, const SolutionKey&) = default;
};

// The inference of one call. The arguments that have no type of their own are typed one at a time,
// so that each is asked for what the ones before it have fixed.
struct Inference {
    Bindings bindings;  // what is bound so far
    // The type arguments that the receiver or an alias gives the owner; unset where they are
    // inferred.
    // NOLINTNEXTLINE(readability-redundant-member-init): -Wmissing-designated-field-initializers
    std::optional<ListRef> receiver{};
    bool arranged{};  // the pending arguments are in order and the others pushed
    // NOLINTNEXTLINE(readability-redundant-member-init): -Wmissing-designated-field-initializers
    std::vector<std::uint32_t> pending{};  // those arguments, in the order they are typed
    std::size_t typed{};                   // of pending, those that are pushed
    // NOLINTNEXTLINE(readability-redundant-member-init): -Wmissing-designated-field-initializers
    std::optional<std::reference_wrapper<Solution>> solution{};  // once the others are typed
    bool mismatched{};                                           // a pending argument does not fit
    // Of a struct literal: the values of its known fields, which are the arguments.
    // NOLINTNEXTLINE(readability-redundant-member-init): -Wmissing-designated-field-initializers
    std::vector<CallArg> values{};
    // Of a literal with a missing, unknown or repeated field, which is its mistake: nothing is
    // then reported as unfixed.
    bool incomplete{};
    // The reports and recorded expressions before the arguments were typed.
    std::size_t reports{};
    std::size_t records{};
    // Of a call through a constraint: the type parameter that it is made on.
    std::optional<TypeRef> constrained = std::nullopt;
};

// A span into the values of one stays valid when InferenceState::inferences grows, which moves the
// elements.
static_assert(std::is_nothrow_move_constructible_v<Inference>);

// What the fill of a solved use takes to an expression: the type that it has there.
struct Filling {
    ExprId expr;
    TypeRef target;
    ViewSite site{ViewSite::none};
    bool check{};  // what it was compared with held what was not solved yet
    bool quiet{};  // the use has a report, so nothing more is compared
};

// A generic use inside another whose type is not solved yet: it is finished when the fill of the
// other reaches it with that type, so that it is checked once, against what is solved.
struct Suspended {
    Inference inference;
    Callee callee;
    std::span<const CallArg> arguments;  // of the syntax tree, or of the inference
    TypeRef expected;                    // what it was typed with, which has what is not solved
};

// A catch with a name for the error, typed inside a use whose failure type is not solved yet. Its
// handler is typed with its reports held and the name an error, and typed again, with what the use
// has solved, at the end of the use (retype_catches).
struct PendingCatch {
    ExprWork work;   // the catch, as it stood when the handler was pushed
    ExprId operand;  // what is caught: the handler's expressions come after it
    ExprId handler;  // its expressions end with it
    bool muted{};    // the handler is being typed
};

// The generic calls under way and what waits for them.
struct InferenceState {
    std::vector<Inference> inferences;  // of the calls under way, the innermost last
    std::map<SolutionKey, Solution> solutions;
    // Of the generic use that is under way, by ExprId of the body's module: the uses inside it that
    // wait for its solved types, those that are concluded, and the cases that could not be named.
    std::map<std::uint32_t, Suspended> suspended;
    std::set<std::uint32_t> concluded;
    std::set<std::uint32_t> unnamed;
    // The catches of the use that is under way whose handler is typed again, by ExprId.
    std::map<std::uint32_t, PendingCatch> catches;
};

// Whether what is typed is inside a generic use, which may solve what is not solved yet.
[[nodiscard]] inline bool under_way(const InferenceState& state) noexcept {
    return !state.inferences.empty();
}

}  // namespace nex::analysis::detail
