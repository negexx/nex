// The built-in names (slice 4 spec, Built-in names; reference, appendix): one table of the types
// with their members and cases, the functions, the constraints and the attributes.
#pragma once

#include "frontend/syntax.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace nex::names {

// Where a built-in type is found: with no import, in std.fs, or never by its name.
enum class BuiltinHome : std::uint8_t { prelude, std_fs, hidden };

// A field or a method of a built-in type. The result and the error are names of built-in types,
// and an error is empty when the member does not throw. The element is that of an Option, View or
// Vec result, and empty for any other. The parameters are the types in the order written. In the
// result, the element and the parameters, "T" is the element type of the receiver, "View<T>" a
// view of such, and "E" the error type of the Result before it. A static method with a "T" has the
// element that its use fixes. The receiver is none for a field and static_fn for a static method,
// and modes holds one access mode for each parameter, both as the reference's described signatures
// give them.
struct BuiltinMember {
    std::string_view name;
    bool method{};
    bool is_static{};
    std::string_view result;
    std::string_view error;
    std::string_view element;
    std::span<const std::string_view> params;
    Receiver receiver{};
    std::span<const AccessMode> modes;
    bool copy_element{};  // only a receiver with a `Copy` element has the member
};

struct BuiltinType {
    std::string_view name;
    BuiltinHome home{};
    bool numeric{};
    std::span<const BuiltinMember> members;
    std::span<const std::string_view> cases;
};

// print has no parameters here: its argument is checked by a rule of its own, as that of
// expect.equal is. The modes are listed only where they are not one read parameter. replace is
// generic: "T" is the type that its call fixes.
struct BuiltinFunction {
    std::string_view name;
    std::string_view result;
    std::span<const std::string_view> params;
    std::span<const AccessMode> modes;
};

// The prelude types in the order of the appendix, then those of std.fs, then the hidden ones: the
// array type "[T; n]" and the type of the test context "expect".
[[nodiscard]] std::span<const BuiltinType> builtin_types() noexcept;
[[nodiscard]] std::span<const BuiltinFunction> builtin_functions() noexcept;
[[nodiscard]] std::span<const std::string_view> builtin_constraints() noexcept;
// The attributes that the first version knows.
[[nodiscard]] std::span<const std::string_view> builtin_attributes() noexcept;
// The field or method of a built-in type, both by name; nullopt when the table has none. A member
// is a few views and flags, so the result is a copy. Its views and spans are of static data.
[[nodiscard]] std::optional<BuiltinMember> find_builtin_member(std::string_view type,
                                                               std::string_view member) noexcept;

}  // namespace nex::names
