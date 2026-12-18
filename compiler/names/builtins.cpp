#include "names/builtins.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>

namespace nex::names {

namespace {

[[nodiscard]] constexpr BuiltinMember field(std::string_view name,
                                            std::string_view result) noexcept {
    return BuiltinMember{
        .name = name, .method = false, .is_static = false, .result = result, .error = {}};
}

[[nodiscard]] constexpr BuiltinMember method(std::string_view name, std::string_view result,
                                             std::string_view error = {}) noexcept {
    return BuiltinMember{
        .name = name, .method = true, .is_static = false, .result = result, .error = error};
}

[[nodiscard]] constexpr BuiltinMember static_method(std::string_view name, std::string_view result,
                                                    std::string_view error) noexcept {
    return BuiltinMember{
        .name = name, .method = true, .is_static = true, .result = result, .error = error};
}

constexpr std::array kStrMembers{field("len", "usize"), method("bytes", "View")};

// The members of View<T>, which the array type has too.
constexpr std::array kViewMembers{field("len", "usize"), method("get", "Option")};

constexpr std::array kViewMutMembers{field("len", "usize")};

constexpr std::array kBufferMembers{
    field("len", "usize"),           method("get", "Option"),
    method("clear", "void"),         method("try_reserve", "void", "AllocError"),
    method("push_reserved", "void"), method("try_push", "void", "AllocError"),
};

constexpr std::array kFileMembers{
    static_method("open", "File", "IoError"),
    method("close", "void", "IoError"),
};

constexpr std::array kExpectMembers{method("error", "void"), method("equal", "void")};

constexpr std::array<std::string_view, 2> kOptionCases{"some", "none"};
constexpr std::array<std::string_view, 2> kResultCases{"ok", "err"};

[[nodiscard]] constexpr BuiltinType type_in(BuiltinHome home, std::string_view name,
                                            std::span<const BuiltinMember> members = {},
                                            std::span<const std::string_view> cases = {}) noexcept {
    return BuiltinType{
        .name = name, .home = home, .numeric = false, .members = members, .cases = cases};
}

[[nodiscard]] constexpr BuiltinType
prelude_type(std::string_view name, std::span<const BuiltinMember> members = {},
             std::span<const std::string_view> cases = {}) noexcept {
    return type_in(BuiltinHome::prelude, name, members, cases);
}

[[nodiscard]] constexpr BuiltinType numeric_type(std::string_view name) noexcept {
    return BuiltinType{
        .name = name, .home = BuiltinHome::prelude, .numeric = true, .members = {}, .cases = {}};
}

constexpr std::array kTypes{
    prelude_type("bool"),
    numeric_type("i8"),
    numeric_type("i16"),
    numeric_type("i32"),
    numeric_type("i64"),
    numeric_type("u8"),
    numeric_type("u16"),
    numeric_type("u32"),
    numeric_type("u64"),
    numeric_type("isize"),
    numeric_type("usize"),
    numeric_type("f32"),
    numeric_type("f64"),
    prelude_type("void"),
    prelude_type("str", kStrMembers),
    prelude_type("String"),
    prelude_type("View", kViewMembers),
    prelude_type("ViewMut", kViewMutMembers),
    prelude_type("Buffer", kBufferMembers),
    prelude_type("Option", {}, kOptionCases),
    prelude_type("Result", {}, kResultCases),
    prelude_type("AllocError"),
    type_in(BuiltinHome::std_fs, "File", kFileMembers),
    type_in(BuiltinHome::std_fs, "IoError"),
    type_in(BuiltinHome::hidden, "[T; n]", kViewMembers),
    type_in(BuiltinHome::hidden, "expect", kExpectMembers),
};

constexpr std::array kFunctions{
    BuiltinFunction{.name = "print", .result = "void"},
    BuiltinFunction{.name = "assert", .result = "void"},
};

constexpr std::array<std::string_view, 2> kConstraints{"Copy", "Ordered"};
constexpr std::array<std::string_view, 2> kAttributes{"repr", "export"};

}  // namespace

std::span<const BuiltinType> builtin_types() noexcept { return kTypes; }

std::span<const BuiltinFunction> builtin_functions() noexcept { return kFunctions; }

std::span<const std::string_view> builtin_constraints() noexcept { return kConstraints; }

std::span<const std::string_view> builtin_attributes() noexcept { return kAttributes; }

std::optional<BuiltinMember> find_builtin_member(std::string_view type,
                                                 std::string_view member) noexcept {
    const auto found = std::ranges::find(kTypes, type, &BuiltinType::name);
    if (found == kTypes.end()) {
        return std::nullopt;
    }
    const auto at = std::ranges::find(found->members, member, &BuiltinMember::name);
    return at == found->members.end() ? std::nullopt : std::optional{*at};
}

}  // namespace nex::names
