// What a type holds that a view can be borrowed from: the one answer for the headers of signatures
// and for the loans of bodies, which ask it of instantiated types too. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"

#include <functional>
#include <map>
#include <span>

namespace nex::analysis::detail {

// It refers to the analysis, which must outlive it and whose declarations are declared. Types may
// be interned between two questions. What is found of a type is kept, and every walk is iterative.
class StorageFacts {
public:
    explicit StorageFacts(const Analysis& analysis) : analysis_{analysis} {}

    // Whether it contains borrowable storage (reference, Borrowable storage). A bare T has none.
    [[nodiscard]] bool holds_storage(TypeRef type);
    // Whether it is a generic parameter or holds one by value, as Box<T> does. What is behind a
    // view or in a Buffer is not held by value.
    [[nodiscard]] bool holds_parameter(TypeRef type);
    // Whether the type itself says that it holds data, whatever a struct has in its fields: a view,
    // an array, a Buffer or a String, an Option of one, or a Result with one as its success.
    [[nodiscard]] bool visibly_holds(TypeRef type);
    // Whether a view may be borrowed from a value of it: it contains storage, or holds by value
    // what may have some. So may a type that a use has not solved yet.
    [[nodiscard]] bool may_lend(TypeRef type);

private:
    struct Facts {
        bool storage{};
        bool parameter{};
        bool visible{};
    };

    [[nodiscard]] const Facts& facts(TypeRef type);
    // The facts of a type from those of its type arguments, which are found.
    [[nodiscard]] Facts facts_from_parts(TypeRef type, std::span<const TypeRef> parts) const;

    std::reference_wrapper<const Analysis> analysis_;
    std::map<TypeRef, Facts> facts_;
};

}  // namespace nex::analysis::detail
