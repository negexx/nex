#include "names/builtins.hpp"

#include "frontend/syntax.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>

namespace nex::names {

namespace {

// The types of the parameters, as BuiltinMember describes them.
using Params = std::span<const std::string_view>;

constexpr std::array<std::string_view, 1> kAllocator{"Allocator"};
constexpr std::array<std::string_view, 1> kBool{"bool"};
constexpr std::array<std::string_view, 1> kElement{"T"};
constexpr std::array<std::string_view, 1> kStr{"str"};
constexpr std::array<std::string_view, 1> kUsize{"usize"};
constexpr std::array<std::string_view, 1> kViewOfElements{"View<T>"};
constexpr std::array<std::string_view, 2> kUsizeAndElement{"usize", "T"};
constexpr std::array<std::string_view, 2> kResultAndError{"Result", "E"};
constexpr std::array<std::string_view, 2> kElementElement{"T", "T"};

constexpr std::array<AccessMode, 1> kRead{AccessMode::read};
constexpr std::array<AccessMode, 1> kTake{AccessMode::take};
constexpr std::array<AccessMode, 2> kReadRead{AccessMode::read, AccessMode::read};
constexpr std::array<AccessMode, 2> kReadTake{AccessMode::read, AccessMode::take};
constexpr std::array<AccessMode, 2> kEditTake{AccessMode::edit, AccessMode::take};

using Modes = std::span<const AccessMode>;

[[nodiscard]] constexpr BuiltinMember field(std::string_view name,
                                            std::string_view result) noexcept {
    return BuiltinMember{.name = name,
                         .method = false,
                         .is_static = false,
                         .result = result,
                         .error = {},
                         .element = {},
                         .params = {},
                         .receiver = Receiver::none,
                         .modes = {}};
}

[[nodiscard]] constexpr BuiltinMember method(std::string_view name, std::string_view result,
                                             Receiver receiver, Params params = {},
                                             Modes modes = {}, std::string_view error = {},
                                             std::string_view element = {},
                                             bool copy_element = false) noexcept {
    return BuiltinMember{.name = name,
                         .method = true,
                         .is_static = false,
                         .result = result,
                         .error = error,
                         .element = element,
                         .params = params,
                         .receiver = receiver,
                         .modes = modes,
                         .copy_element = copy_element};
}

// A method whose result has an element: an Option or a View. It reads its receiver.
[[nodiscard]] constexpr BuiltinMember method_of(std::string_view name, std::string_view result,
                                                std::string_view element, Params params = {},
                                                Modes modes = {},
                                                bool copy_element = false) noexcept {
    return BuiltinMember{.name = name,
                         .method = true,
                         .is_static = false,
                         .result = result,
                         .error = {},
                         .element = element,
                         .params = params,
                         .receiver = Receiver::read,
                         .modes = modes,
                         .copy_element = copy_element};
}

[[nodiscard]] constexpr BuiltinMember static_method(std::string_view name, std::string_view result,
                                                    Params params, Modes modes,
                                                    std::string_view error,
                                                    std::string_view element = {}) noexcept {
    return BuiltinMember{.name = name,
                         .method = true,
                         .is_static = true,
                         .result = result,
                         .error = error,
                         .element = element,
                         .params = params,
                         .receiver = Receiver::static_fn,
                         .modes = modes};
}

constexpr std::array kStrMembers{field("len", "usize"), method_of("bytes", "View", "u8")};

// The members of View<T>, which the array type has too.
constexpr std::array kViewMembers{field("len", "usize"),
                                  method_of("get", "Option", "T", kUsize, kRead, true)};

constexpr std::array kViewMutMembers{field("len", "usize")};

constexpr std::array kVecMembers{
    field("len", "usize"),
    method_of("get", "Option", "T", kUsize, kRead, true),
    method("clear", "void", Receiver::edit),
    method("reserve", "void", Receiver::edit, kUsize, kRead, "AllocError"),
    method("push_reserved", "void", Receiver::edit, kElement, kTake),
    method("push", "void", Receiver::edit, kElement, kTake, "AllocError"),
    method("allocator", "Allocator", Receiver::read),
    method("clone", "Vec", Receiver::read, kAllocator, kRead, "AllocError", "T", true),
    method("insert", "void", Receiver::edit, kUsizeAndElement, kReadTake, "AllocError"),
    method("remove", "T", Receiver::edit, kUsize, kRead),
    method("extend", "void", Receiver::edit, kViewOfElements, kRead, "AllocError", {}, true),
    method("pop", "Option", Receiver::edit, {}, {}, {}, "T"),
    static_method("new", "Vec", {}, {}, {}, "T"),
    static_method("new_in", "Vec", kAllocator, kRead, {}, "T"),
};

constexpr std::array kAllocatorMembers{
    static_method("heap", "Allocator", {}, {}, {}),
};

constexpr std::array kFileMembers{
    static_method("open", "File", kStr, kRead, "IoError"),
    method("close", "void", Receiver::take, {}, {}, "IoError"),
};

constexpr std::array kExpectMembers{
    method("error", "void", Receiver::read, kResultAndError, kReadRead),
    method("equal", "void", Receiver::read)};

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
    prelude_type("Vec", kVecMembers),
    prelude_type("Option", {}, kOptionCases),
    prelude_type("Result", {}, kResultCases),
    prelude_type("AllocError"),
    prelude_type("Allocator", kAllocatorMembers),
    type_in(BuiltinHome::std_fs, "File", kFileMembers),
    type_in(BuiltinHome::std_fs, "IoError"),
    type_in(BuiltinHome::hidden, "[T; n]", kViewMembers),
    type_in(BuiltinHome::hidden, "expect", kExpectMembers),
};

constexpr std::array kFunctions{
    BuiltinFunction{.name = "print", .result = "void", .params = {}, .modes = {}},
    BuiltinFunction{.name = "assert", .result = "void", .params = kBool, .modes = {}},
    BuiltinFunction{
        .name = "replace", .result = "T", .params = kElementElement, .modes = kEditTake},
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
