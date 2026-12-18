// The built-in names (slice 4 spec, Built-in names; reference, appendix): one table of the types
// with their members and cases, the functions, the constraints and the attributes.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace nex::names {

// Where a built-in type is found: with no import, in std.fs, or never by its name.
enum class BuiltinHome : std::uint8_t { prelude, std_fs, hidden };

// A field or a method of a built-in type. The result and the error are names of built-in types,
// and an error is empty when the member does not throw.
struct BuiltinMember {
    std::string_view name;
    bool method{};
    bool is_static{};
    std::string_view result;
    std::string_view error;
};

struct BuiltinType {
    std::string_view name;
    BuiltinHome home{};
    bool numeric{};
    std::span<const BuiltinMember> members;
    std::span<const std::string_view> cases;
};

struct BuiltinFunction {
    std::string_view name;
    std::string_view result;
};

// The prelude types in the order of the appendix, then those of std.fs, then the hidden ones: the
// array type "[T; n]" and the type of the test context "expect".
[[nodiscard]] std::span<const BuiltinType> builtin_types() noexcept;
[[nodiscard]] std::span<const BuiltinFunction> builtin_functions() noexcept;
[[nodiscard]] std::span<const std::string_view> builtin_constraints() noexcept;
// The attributes that the first version knows.
[[nodiscard]] std::span<const std::string_view> builtin_attributes() noexcept;
// The field or method of a built-in type, both by name; nullopt when the table has none. A member
// is a few views and flags, so the result is a copy and keeps no pointer into the table.
[[nodiscard]] std::optional<BuiltinMember> find_builtin_member(std::string_view type,
                                                               std::string_view member) noexcept;

}  // namespace nex::names
