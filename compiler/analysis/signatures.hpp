// What the generic declarations say of their type parameters: the signatures that a use of one is
// checked against, and the parameters that a type mentions. It needs no walk. Internal to
// nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "names/package.hpp"
#include "names/resolution.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace nex::analysis::detail {

struct Context;

// What the signature of a generic function or method says of the type parameters that a use of it
// binds, what a struct or enum says of its own, and what a struct literal or an enum case says of
// those of its struct or enum. Found once for each.
//
// The parameters have positions in a binding state: the first owner_count are those of the struct
// or enum that declares the method, and then come those of the declaration itself. A method of a
// generic struct does not copy the parameters of the struct: it refers to its signature.
struct GenericSignature {
    names::SymbolId symbol;
    // Of a method that is declared in the body of a generic struct: the signature of the struct.
    std::optional<std::reference_wrapper<const GenericSignature>> owner = std::nullopt;
    std::vector<TypeRef> own;  // the generic_param types that it declares, sorted
    // By own: its place in the <...> of the declaration.
    std::vector<std::uint32_t> index;
    // The parameters as two lists, those of the owner and the declaration's own, so that no use
    // has to split one. For a struct or enum, declared_owner holds its parameters.
    std::uint32_t owner_count{};
    ListRef declared_owner;
    ListRef declared;
    // The rest is of a function or method. Where the receiver or an alias gives the arguments of
    // the owner, the parameters of the owner are not counted among those that are inferred.
    std::vector<bool> generic;  // by parameter: its type mentions one that is inferred
    bool in_result{};           // the result mentions one that is inferred
    // For each of those, the positions of the parameters that mention it: each set once.
    std::vector<std::vector<std::uint32_t>> groups;
    bool result_unfixed{};  // one that the result mentions is mentioned by no parameter
    bool wraps{};           // the result is no parameter of its own, but puts them into a type
    // Of a constructor or a case: a use of it is one of the struct or enum, its owner.
    bool of_type{};
    // Of a static of a built-in type: it has no body, so a use of it is no instance.
    bool built_in{};
    // Of the prelude's replace: its first argument is marked `edit`, and its T is checked as a
    // type argument.
    bool replaces{};
    // Of a constructor: its number, which tells its solutions from those for another order of
    // the fields.
    std::uint32_t variant{};
};

// A struct literal as a call: its parameters are the types of the fields that it gives, in the
// order it gives them, and its result is the struct over its own parameters.
struct Constructor {
    GenericSignature signature;
    std::vector<TypeRef> params;
    TypeRef result;
};

// The number of positions of a binding state of the signature.
[[nodiscard]] inline std::size_t parameters_of(const GenericSignature& signature) noexcept {
    return signature.owner ? signature.owner_count + signature.own.size() : signature.own.size();
}

// Whether the parameter is one that the signature binds: one that it declares, or one of its owner.
[[nodiscard]] inline bool is_own(const GenericSignature& signature, TypeRef type) noexcept {
    return std::ranges::binary_search(signature.own, type) ||
           (signature.owner && std::ranges::binary_search(signature.owner->get().own, type));
}

// The position in a state of a parameter that the signature binds.
[[nodiscard]] inline std::size_t position_of(const GenericSignature& signature,
                                             TypeRef parameter) noexcept {
    const auto found = std::ranges::lower_bound(signature.own, parameter);
    if (found != signature.own.end() && *found == parameter) {
        const std::size_t before = signature.owner ? signature.owner_count : 0;
        return before + signature.index[static_cast<std::size_t>(found - signature.own.begin())];
    }
    if (!signature.owner) {
        return 0;  // not reached: the caller has checked that the signature binds the parameter
    }
    const GenericSignature& owner = signature.owner->get();
    const auto at = std::ranges::lower_bound(owner.own, parameter) - owner.own.begin();
    return owner.index[static_cast<std::size_t>(at)];
}

// It refers to the context, which must outlive it. Each answer is found once, and what it refers to
// is never moved.
class Signatures {
public:
    explicit Signatures(Context& context);
    Signatures(const Signatures&) = delete;
    Signatures(Signatures&&) = delete;
    Signatures& operator=(const Signatures&) = delete;
    Signatures& operator=(Signatures&&) = delete;
    ~Signatures() = default;

    // Of a function, method, struct, enum, enum case, static of a built-in type or replace; nullopt
    // for one that declares no type parameters and has no generic owner. owner_fixed: an alias
    // gives the arguments of the owner, as a receiver does for every method that has one.
    [[nodiscard]] std::optional<std::reference_wrapper<const GenericSignature>>
    of(names::SymbolId declared, bool owner_fixed = false);
    // The signature of a struct or enum: its parameters.
    [[nodiscard]] std::optional<std::reference_wrapper<const GenericSignature>>
    of_nominal(names::SymbolId nominal);
    // Of the literals of the struct that give these fields, in this order.
    [[nodiscard]] const Constructor& constructor(names::SymbolId structure,
                                                 std::span<const names::SymbolId> fields);
    // The generic parameters that a type mentions, sorted.
    [[nodiscard]] const std::vector<TypeRef>& mentioned(TypeRef type);

private:
    // By symbol, and by whether the arguments of its owner are given.
    using Key = std::pair<names::SymbolId, bool>;

    // What of and of_nominal find the first time; nullopt for a declaration that is not generic.
    [[nodiscard]] std::optional<GenericSignature> made(const names::Symbol& named,
                                                       names::SymbolId declared, bool fixed);
    [[nodiscard]] std::optional<GenericSignature> made_nominal(names::SymbolId nominal);
    // Of a static of a built-in type that has an element: the element is its one parameter.
    [[nodiscard]] std::optional<GenericSignature> made_builtin(const names::Symbol& named,
                                                               names::SymbolId declared);
    // Of the prelude's replace<T>(edit place: T, take fresh: T) -> T.
    [[nodiscard]] GenericSignature made_replace(names::SymbolId declared);
    // Keeps what was made under a key that has nothing yet.
    [[nodiscard]] std::optional<std::reference_wrapper<const GenericSignature>>
    keep(const Key& key, std::optional<GenericSignature> signature);
    // Sets the list and the sorted parameters that the declaration at the site declares.
    void declare_parameters(GenericSignature& signature, names::ModuleId module,
                            names::SymbolSite site, std::size_t count);
    // Sets which parameters the arguments mention (generic, groups) and whether the result takes
    // part (in_result, wraps, result_unfixed). fixed: the owner's parameters are not inferred.
    void classify_parameters(GenericSignature& signature, std::span<const TypeRef> params,
                             TypeRef result, bool fixed);

    std::reference_wrapper<Context> context_;
    std::map<Key, std::optional<GenericSignature>> signatures_;  // nullopt: not generic
    std::map<TypeRef, std::vector<TypeRef>> mentioned_;
    // By struct and the fields that a literal gives, in its order. The size numbers the variants.
    std::map<std::pair<names::SymbolId, std::vector<names::SymbolId>>, Constructor> constructors_;
};

}  // namespace nex::analysis::detail
