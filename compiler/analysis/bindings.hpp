// What a use of a generic declaration binds of its type parameters, and the parts of types that are
// matched and substituted for it. It needs no walk. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "analysis/flat_map.hpp"
#include "analysis/persistent_arrays.hpp"
#include "analysis/signatures.hpp"
#include "analysis/work.hpp"
#include "names/resolution.hpp"
#include "support/compact_optional.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// A type or a list of types: a part of what inference walks.
struct Part {
    bool list{};  // the index is that of a ListRef, else of a TypeRef
    std::uint32_t index{};

    friend auto operator<=>(const Part&, const Part&) = default;
};

[[nodiscard]] constexpr Part part_of(TypeRef type) noexcept {
    return Part{.list = false, .index = type.index};
}

[[nodiscard]] constexpr Part part_of(ListRef list) noexcept {
    return Part{.list = true, .index = list.index};
}

// The part at a place of a node of a list.
[[nodiscard]] inline Part part_at(const ListNode& node, std::size_t at) noexcept {
    return node.height == 0 ? part_of(value_at(node, at)) : part_of(child_at(node, at));
}

// The parameters of a signature that a part mentions: 1 at the position of each, and 0 elsewhere.
struct Mentions {
    ArrayRef positions;
    bool linear{};  // none is mentioned twice
};

// The bindings that matching a part of a parameter type against a part of a value type alone would
// add, by position, and whether the value can be of that part.
struct Fragment {
    ArrayRef bound;
    bool fits{};
};

// What a type parameter is bound to. One that the expected result alone gives is tentative: an
// argument that does not fit it replaces it, so that the call gives what its argument is and the
// place that expects something else reports that.
struct Bound {
    TypeRef type;
    bool tentative{};

    friend auto operator<=>(const Bound&, const Bound&) = default;
};

// What a node of a binding state holds.
struct Tally {
    std::uint32_t fixed{};  // the parameters that are bound to a known type
    bool failed{};          // one is bound to error
};

// What substitute writes for a parameter of the function that is not bound. A binding to an array
// of any length, which only the expected result gives, stands only for hinted: else it is
// written as no binding is. failed is of a use at which nothing fixes it, which makes it error.
enum class Unbound : std::uint8_t { handed_off, kept, hinted, failed };

// What a use binds of the parameters of a signature.
struct Bindings {
    std::reference_wrapper<const GenericSignature> signature;
    // By position of the parameter, 0 where it is unbound and else the number of its bound. Equal
    // bindings are one state, whatever the signature.
    ArrayRef state{};
    // What a parameter that nothing binds is written as: failed where a use is unfixed. The state
    // is left as sparse as the arguments made it, so that what a list costs does not grow.
    Unbound unbound{};
};

// Which side of a call a type is matched for: an argument against its parameter, or the expected
// type against the result.
enum class Side : std::uint8_t { argument, result };

// A part of a parameter type and the part of a value type that fragment matches against it.
struct PartPair {
    Part wanted;
    Part found;
};

// A part, and what a state binds of the parameters that it mentions.
struct BoundPart {
    Part part;
    ArrayRef bound;
};

// What one substitution is made for: the bindings, how the unbound are written, and the bindings
// of no parameter.
struct Substitution {
    std::reference_wrapper<const Bindings> from;
    Unbound unbound{};
    ArrayRef none;
};

// What is asked of an argument of a parameter type.
struct Asked {
    bool fixed{};  // every parameter that the type mentions is bound
    TypeRef type;  // with what is unbound as handed_off
};

// Whether the type is, or holds, an array of any length, which only an expected type does.
[[nodiscard]] inline bool is_open(const TypeTable& types, TypeRef type) noexcept {
    return types.openness(type) != Openness::closed;
}

// Matches the types of a signature against those of a use of it, and substitutes what that binds.
// It refers to the types of the context and to the signatures, which must outlive it. What it finds
// for a state, a part or a pair of parts is found once (bindings.cpp, and substitution.cpp for the
// walks over the parts of types). Nothing recurses.
class BindingEngine {
public:
    BindingEngine(Context& context, Signatures& signatures);
    BindingEngine(const BindingEngine&) = delete;
    BindingEngine(BindingEngine&&) = delete;
    BindingEngine& operator=(const BindingEngine&) = delete;
    BindingEngine& operator=(BindingEngine&&) = delete;
    ~BindingEngine() = default;

    // The state that binds none of the parameters.
    [[nodiscard]] ArrayRef empty_state(const GenericSignature& signature);
    // The state that a use of the signature starts from, on a receiver of that instance of the
    // owner: the parameters of the owner bound to its type arguments, and no other. For the
    // signature of a struct or enum, the instance is one of it.
    [[nodiscard]] ArrayRef receiver_state(const GenericSignature& signature, TypeRef receiver);
    // What the instance binds, for the substitution of the uses in its declaration: the type
    // arguments of its owner and then its own, by position. nullopt where the lists have not the
    // sizes of the parameters.
    [[nodiscard]] std::optional<ArrayRef> instance_state(const GenericSignature& signature,
                                                         const Instance& instance);
    // What substitutes the parameters of a generic struct or enum in the declared types of its
    // members with the type arguments of the instance; nullopt for any other type.
    [[nodiscard]] std::optional<Bindings> of_instance(TypeRef instance);

    // The type with what is bound in the place of each parameter. A part is rebuilt once for what
    // is bound of the parameters that it mentions. unbound is taken in place of that of from.
    [[nodiscard]] TypeRef substitute(const Bindings& from, TypeRef type, Unbound unbound);
    // The same for each type of a list.
    [[nodiscard]] ListRef substitute(const Bindings& from, ListRef list, Unbound unbound);
    // The declared type with what is bound: error where it mentions a parameter that is bound to
    // error, and handed_off where it mentions one that nothing has bound.
    [[nodiscard]] TypeRef instantiated(const Bindings& from, TypeRef declared);
    // The type arguments of the owner, written by the signature of the owner, whose positions are
    // the first of the state: what is made for them is then shared by every method of the struct.
    [[nodiscard]] ListRef owner_arguments(const Bindings& from);

    // Binds the parameters that pattern mentions to what stands at their places in value. False
    // where value cannot be of pattern. error and handed_off go with every type.
    // site is where the argument stands, which decides whether a view may be formed from it.
    // A pattern that names no parameter twice is matched by fragment(), whose bindings are merged
    // into those of the use. Another is matched leaf by leaf, at its written size each time.
    [[nodiscard]] bool unify(Bindings& into, TypeRef pattern, TypeRef value, Side side,
                             ViewSite site = ViewSite::none);
    // unify() of an argument against its parameter, found once for each state.
    [[nodiscard]] bool unify_argument(Bindings& into, TypeRef parameter, TypeRef value,
                                      ViewSite site);
    // What is asked of an argument of the parameter, found once for each state.
    [[nodiscard]] Asked asked(const Bindings& from, TypeRef parameter);

    // The position of the first parameter that the use has to fix and that nothing fixes; nullopt
    // where all are fixed. owner_given: the receiver or an alias gives the arguments of the owner,
    // which are then not for the use to fix. deferred: any bound counts, also one that is not
    // solved yet.
    [[nodiscard]] std::optional<std::size_t> first_unfixed(const Bindings& from, bool owner_given,
                                                           bool deferred);
    // Makes error each parameter that the use has to fix and that nothing fixes. deferred: what is
    // bound stays as it is.
    void close_unfixed(Bindings& into, bool owner_given, bool deferred);

private:
    // What a use has to fix: an element that is not 0 at the position of each such parameter, and
    // what is bound at those.
    struct Needed {
        ArrayRef wanted;
        ArrayRef held;
    };

    // The state after a value is matched against a parameter type, and whether it fits.
    struct Matched {
        ArrayRef state;
        bool fits{};
    };

    [[nodiscard]] TypeTable& types() const noexcept { return types_; }

    [[nodiscard]] TypeKind kind_of(TypeRef type) const noexcept { return types().get(type).kind; }

    [[nodiscard]] bool mentions_generic(Part part) const noexcept {
        return part.list ? types().mentions_generic(ListRef{.index = part.index})
                         : types().mentions_generic(TypeRef{.index = part.index});
    }

    [[nodiscard]] bool is_parameter(Part part) const noexcept {
        return !part.list && kind_of(TypeRef{.index = part.index}) == TypeKind::generic_param;
    }

    // The number of a bound in a state, from 1, and the bound that a number names; none for 0.
    [[nodiscard]] std::uint32_t element_of(Bound bound);

    [[nodiscard]] std::optional<Bound> bound_of(std::uint32_t element) const {
        return element == 0 ? std::nullopt : std::optional{bounds_[element - 1]};
    }

    // Whether a bound is to a known type.
    [[nodiscard]] bool is_fixed(const Bound& bound) const noexcept;

    // The states (bindings.cpp).
    // The binding state that binds each position to the type of the list at it. Found once for
    // each node of a list. Iterative.
    [[nodiscard]] ArrayRef state_of(ListRef arguments);
    // What the state holds, found once for each of its nodes. Iterative.
    [[nodiscard]] Tally tally(ArrayRef state);
    [[nodiscard]] Needed needed(const Bindings& from, bool owner_given);
    // The parameters bound in the part of a state: to anything where deferred, and else to a known
    // type.
    [[nodiscard]] std::size_t fixed_in(ArrayRef held, bool deferred);
    [[nodiscard]] bool unify_leaves(Bindings& into, TypeRef pattern, TypeRef value, Side side);
    [[nodiscard]] bool bind(Bindings& into, TypeRef parameter, TypeRef value, Side side);
    // What is bound at a place that holds bound and is given added, both of them numbers of
    // bounds or 0, and whether the two go together.
    [[nodiscard]] Combined combine(std::uint32_t bound, std::uint32_t added, Side side);
    // Binds each parameter of the signature that wanted mentions to what is not known.
    [[nodiscard]] bool bind_mentioned(Bindings& into, TypeRef wanted, TypeRef value, Side side);

    // Over the parts of types (substitution.cpp).
    // The parameters of the signature that the part mentions, found once for each. Iterative.
    [[nodiscard]] Mentions mentions(const GenericSignature& signature, Part part);
    // What mentions gives for a part without a walk, and for a type or a list node from what is
    // under it; where something under it is not known yet, that is added to waiting.
    [[nodiscard]] std::optional<Mentions> known_mentions(const GenericSignature& signature,
                                                         Part part);
    [[nodiscard]] std::optional<Mentions> type_mentions(const GenericSignature& signature,
                                                        TypeRef type, std::vector<Part>& waiting);
    [[nodiscard]] std::optional<Mentions> list_mentions(const GenericSignature& signature,
                                                        ListRef list, std::vector<Part>& waiting);
    // The positions that each item of a node of a declared list mentions, found once for it.
    [[nodiscard]] const std::vector<ArrayRef>& item_positions(const GenericSignature& signature,
                                                              ListRef list);
    // What a parameter is written as, where bound holds what the state binds at its position.
    [[nodiscard]] TypeRef substituted_parameter(const Bindings& from, TypeRef parameter,
                                                ArrayRef bound, Unbound unbound);
    // For a pattern that names no parameter twice: what matching it against the value alone would
    // bind, found once for each pair of parts. Iterative (substitution.cpp).
    [[nodiscard]] Fragment fragment(const Bindings& into, TypeRef pattern, TypeRef value,
                                    Side side);
    // What fragment gives for a pair without a walk, and for two types or two list nodes from
    // what is under them; where a pair under it is not matched yet, that is added to waiting.
    [[nodiscard]] std::optional<Fragment> known_fragment(const Bindings& into, const PartPair& pair,
                                                         Side side);
    [[nodiscard]] std::optional<Fragment> pair_fragment(const Bindings& into, const PartPair& pair,
                                                        Side side, std::vector<PartPair>& waiting);
    [[nodiscard]] std::optional<Fragment> list_fragment(const Bindings& into, const PartPair& pair,
                                                        Side side, std::vector<PartPair>& waiting);
    // The fragment of two types where their argument lists do not decide it; else nullopt.
    [[nodiscard]] std::optional<Fragment> type_fragment(const Bindings& into, TypeRef pattern,
                                                        TypeRef value, Side side);
    // substitute() of a type or a list: the index of what is made.
    [[nodiscard]] std::uint32_t substitute_part(const Bindings& from, Part part, Unbound unbound);
    // The part under one whose bindings are bound, with what of them it mentions. A parameter
    // reads them as they are.
    [[nodiscard]] BoundPart bound_under(const Substitution& by, Part part, ArrayRef bound);
    // The index of what stands for the item where no walk is needed for it, and for a type or a
    // list node from what is under it; where something under it is not made yet, that is added to
    // waiting.
    [[nodiscard]] std::optional<std::uint32_t> known_substitution(const Substitution& by,
                                                                  const BoundPart& item);
    [[nodiscard]] std::optional<std::uint32_t>
    substitute_type(const Substitution& by, const BoundPart& item, std::vector<BoundPart>& waiting);
    [[nodiscard]] std::optional<std::uint32_t>
    substitute_list(const Substitution& by, const BoundPart& item, std::vector<BoundPart>& waiting);
    // Whether the part, under these bindings, binds nothing of what it mentions.
    [[nodiscard]] bool binds_nothing(const Substitution& by, const BoundPart& item) const;

    std::reference_wrapper<TypeTable> types_;
    std::reference_wrapper<Signatures> signatures_;
    PersistentArrays bindings_;  // the states, and the masks of the signatures
    std::vector<Bound> bounds_;  // by number, from 1
    std::map<Bound, std::uint32_t> bound_numbers_;
    std::vector<CompactOptional<std::uint32_t>> tallies_;  // by node of bindings_, each packed
    std::map<ListRef, ArrayRef> states_;  // of state_of, by node of a list of types
    // Equal bindings are one state whatever the signature, so what is found for a state is kept by
    // its symbol too. By symbol, state, parameter, value and whether a view may be formed there.
    std::map<std::tuple<names::SymbolId, ArrayRef, TypeRef, TypeRef, ViewSite>, Matched> matched_;
    // By symbol, state and parameter.
    std::map<std::tuple<names::SymbolId, ArrayRef, TypeRef>, Asked> asked_;
    std::map<std::pair<names::SymbolId, Part>, Mentions> mentions_;
    std::map<std::pair<names::SymbolId, ListRef>, std::vector<ArrayRef>> item_positions_;
    // By symbol, side, part of the pattern and part of the value.
    FlatMap<4, Fragment> fragments_;
    std::array<MergeMemo, 2> merged_;  // by Side, of the fragments that are merged into a state
    MergeMemo closing_;                // of the merges of close_unfixed
    // By symbol, how the unbound are written, part and what is bound of the parameters that it
    // mentions: the index of the type or list that is made.
    FlatMap<4, std::uint32_t> substitutions_;
};

}  // namespace nex::analysis::detail
