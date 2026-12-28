// The items of the walk's stack that stand for a node of the tree, and what they say of it: the
// expression or statement with its step, the site of a view, and how a call is checked. The walker
// and the rules around it share them. Internal to nex_analysis.
#pragma once

#include "analysis/analysis.hpp"
#include "frontend/syntax.hpp"
#include "names/package.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>

namespace nex::analysis::detail {

struct GenericSignature;

// An expression of any module.
struct ExprRef {
    names::ModuleId module;
    ExprId expr;
};

// The places where a view can be formed from an owner, and what view each forms (spec, Views,
// arrays and indexing).
enum class ViewSite : std::uint8_t {
    none,
    read_parameter,  // an argument of a read parameter: a View
    edit_parameter,  // an argument of an edit parameter: a ViewMut
    value,           // a let or var initializer, or a returned value: either
};

[[nodiscard]] constexpr bool may_form(ViewSite site, TypeKind view) noexcept {
    switch (site) {
        case ViewSite::read_parameter:
            return view == TypeKind::view;
        case ViewSite::edit_parameter:
            return view == TypeKind::view_mut;
        case ViewSite::value:
            return view == TypeKind::view || view == TypeKind::view_mut;
        case ViewSite::none:
            break;
    }
    return false;
}

// The site of the argument at a position. A take parameter forms no view, and neither does what has
// no declared modes: a case, or a built-in function or method, whose view parameters are take ones.
[[nodiscard]] inline ViewSite parameter_site(std::span<const AccessMode> modes,
                                             std::size_t at) noexcept {
    if (at >= modes.size() || modes[at] == AccessMode::take) {
        return ViewSite::none;
    }
    return modes[at] == AccessMode::edit ? ViewSite::edit_parameter : ViewSite::read_parameter;
}

struct ExprWork {
    ExprId expr;
    std::uint32_t step{};
    std::optional<TypeRef> expected;  // nullopt: it is synthesized
    ViewSite site{ViewSite::none};    // where a view can be formed from what it gives
    bool returned{};  // its value is a returned one, through parentheses and match arms
};

struct StmtWork {
    StmtId stmt;
    std::uint32_t step{};
    std::size_t reports{};  // those before the statement: of a const and a comptime assert
};

// Types an array length of an annotation, and notes whether that found a mistake.
struct LengthWork {
    ExprId length;
    std::optional<std::size_t> reports;  // those before it: nullopt until it begins
};

// How the arguments of a call are checked.
enum class CallForm : std::uint8_t {
    parameters,    // each against its parameter
    print,         // one argument, which is synthesized
    wraps,         // Option.some with no T to take: Option of the type of its argument
    expect_equal,  // two integers or two bool values
    expect_error,  // a Result, and then a value of its error type
};

// What a call names: a function, a method, a case with a payload or a constructor.
struct Callee {
    CallForm form{};
    // Of CallForm::parameters: the parameters or the payload. A view of storage that does not move,
    // so that a call costs no more for a long list.
    std::span<const TypeRef> params;
    // Of a declared function or method, the access modes of its parameters.
    std::span<const AccessMode> modes;
    TypeRef result;  // Result<T, E> for a function that throws
    // Set for a generic function or method, and for a method of a generic struct, whose params and
    // result are as declared.
    std::optional<std::reference_wrapper<const GenericSignature>> generic = std::nullopt;
    // Of a method of a generic struct: the instance that the receiver or an alias names, whose
    // type arguments the parameters of the struct have.
    std::optional<TypeRef> receiver = std::nullopt;
    // Of a call through a constraint, a method or a static one: the type parameter that it is made
    // on. The callee is then a signature of an interface.
    std::optional<TypeRef> constrained = std::nullopt;
};

}  // namespace nex::analysis::detail
