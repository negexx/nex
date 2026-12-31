#include "ir/c_signature.hpp"

#include "ir/ir.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::ir {
namespace {

// The keywords of C23 and C++23, but for those that start with an underscore.
constexpr std::array kKeywords = std::to_array<std::string_view>({"alignas",
                                                                  "alignof",
                                                                  "and",
                                                                  "and_eq",
                                                                  "asm",
                                                                  "auto",
                                                                  "bitand",
                                                                  "bitor",
                                                                  "bool",
                                                                  "break",
                                                                  "case",
                                                                  "catch",
                                                                  "char",
                                                                  "char8_t",
                                                                  "char16_t",
                                                                  "char32_t",
                                                                  "class",
                                                                  "compl",
                                                                  "concept",
                                                                  "const",
                                                                  "const_cast",
                                                                  "consteval",
                                                                  "constexpr",
                                                                  "constinit",
                                                                  "continue",
                                                                  "co_await",
                                                                  "co_return",
                                                                  "co_yield",
                                                                  "decltype",
                                                                  "default",
                                                                  "delete",
                                                                  "do",
                                                                  "double",
                                                                  "dynamic_cast",
                                                                  "else",
                                                                  "enum",
                                                                  "explicit",
                                                                  "export",
                                                                  "extern",
                                                                  "false",
                                                                  "float",
                                                                  "for",
                                                                  "friend",
                                                                  "goto",
                                                                  "if",
                                                                  "inline",
                                                                  "int",
                                                                  "long",
                                                                  "mutable",
                                                                  "namespace",
                                                                  "new",
                                                                  "noexcept",
                                                                  "not",
                                                                  "not_eq",
                                                                  "nullptr",
                                                                  "operator",
                                                                  "or",
                                                                  "or_eq",
                                                                  "private",
                                                                  "protected",
                                                                  "public",
                                                                  "register",
                                                                  "reinterpret_cast",
                                                                  "requires",
                                                                  "restrict",
                                                                  "return",
                                                                  "short",
                                                                  "signed",
                                                                  "sizeof",
                                                                  "static",
                                                                  "static_assert",
                                                                  "static_cast",
                                                                  "struct",
                                                                  "switch",
                                                                  "template",
                                                                  "this",
                                                                  "thread_local",
                                                                  "throw",
                                                                  "true",
                                                                  "try",
                                                                  "typedef",
                                                                  "typeid",
                                                                  "typename",
                                                                  "typeof",
                                                                  "typeof_unqual",
                                                                  "union",
                                                                  "unsigned",
                                                                  "using",
                                                                  "virtual",
                                                                  "void",
                                                                  "volatile",
                                                                  "wchar_t",
                                                                  "while",
                                                                  "xor",
                                                                  "xor_eq"});

// The names of <stdint.h> and <stddef.h> in C23. The <stddef.h> of Windows also
// has errno and, through corecrt.h and vcruntime.h, the types after it.
constexpr std::array kStandardNames = std::to_array<std::string_view>({"int8_t",
                                                                       "int16_t",
                                                                       "int32_t",
                                                                       "int64_t",
                                                                       "uint8_t",
                                                                       "uint16_t",
                                                                       "uint32_t",
                                                                       "uint64_t",
                                                                       "int_least8_t",
                                                                       "int_least16_t",
                                                                       "int_least32_t",
                                                                       "int_least64_t",
                                                                       "uint_least8_t",
                                                                       "uint_least16_t",
                                                                       "uint_least32_t",
                                                                       "uint_least64_t",
                                                                       "int_fast8_t",
                                                                       "int_fast16_t",
                                                                       "int_fast32_t",
                                                                       "int_fast64_t",
                                                                       "uint_fast8_t",
                                                                       "uint_fast16_t",
                                                                       "uint_fast32_t",
                                                                       "uint_fast64_t",
                                                                       "intptr_t",
                                                                       "uintptr_t",
                                                                       "intmax_t",
                                                                       "uintmax_t",
                                                                       "INT8_MIN",
                                                                       "INT16_MIN",
                                                                       "INT32_MIN",
                                                                       "INT64_MIN",
                                                                       "INT8_MAX",
                                                                       "INT16_MAX",
                                                                       "INT32_MAX",
                                                                       "INT64_MAX",
                                                                       "UINT8_MAX",
                                                                       "UINT16_MAX",
                                                                       "UINT32_MAX",
                                                                       "UINT64_MAX",
                                                                       "INT8_WIDTH",
                                                                       "INT16_WIDTH",
                                                                       "INT32_WIDTH",
                                                                       "INT64_WIDTH",
                                                                       "UINT8_WIDTH",
                                                                       "UINT16_WIDTH",
                                                                       "UINT32_WIDTH",
                                                                       "UINT64_WIDTH",
                                                                       "INT_LEAST8_MIN",
                                                                       "INT_LEAST16_MIN",
                                                                       "INT_LEAST32_MIN",
                                                                       "INT_LEAST64_MIN",
                                                                       "INT_LEAST8_MAX",
                                                                       "INT_LEAST16_MAX",
                                                                       "INT_LEAST32_MAX",
                                                                       "INT_LEAST64_MAX",
                                                                       "UINT_LEAST8_MAX",
                                                                       "UINT_LEAST16_MAX",
                                                                       "UINT_LEAST32_MAX",
                                                                       "UINT_LEAST64_MAX",
                                                                       "INT_LEAST8_WIDTH",
                                                                       "INT_LEAST16_WIDTH",
                                                                       "INT_LEAST32_WIDTH",
                                                                       "INT_LEAST64_WIDTH",
                                                                       "UINT_LEAST8_WIDTH",
                                                                       "UINT_LEAST16_WIDTH",
                                                                       "UINT_LEAST32_WIDTH",
                                                                       "UINT_LEAST64_WIDTH",
                                                                       "INT_FAST8_MIN",
                                                                       "INT_FAST16_MIN",
                                                                       "INT_FAST32_MIN",
                                                                       "INT_FAST64_MIN",
                                                                       "INT_FAST8_MAX",
                                                                       "INT_FAST16_MAX",
                                                                       "INT_FAST32_MAX",
                                                                       "INT_FAST64_MAX",
                                                                       "UINT_FAST8_MAX",
                                                                       "UINT_FAST16_MAX",
                                                                       "UINT_FAST32_MAX",
                                                                       "UINT_FAST64_MAX",
                                                                       "INT_FAST8_WIDTH",
                                                                       "INT_FAST16_WIDTH",
                                                                       "INT_FAST32_WIDTH",
                                                                       "INT_FAST64_WIDTH",
                                                                       "UINT_FAST8_WIDTH",
                                                                       "UINT_FAST16_WIDTH",
                                                                       "UINT_FAST32_WIDTH",
                                                                       "UINT_FAST64_WIDTH",
                                                                       "INTPTR_MIN",
                                                                       "INTPTR_MAX",
                                                                       "INTPTR_WIDTH",
                                                                       "UINTPTR_MAX",
                                                                       "UINTPTR_WIDTH",
                                                                       "INTMAX_MIN",
                                                                       "INTMAX_MAX",
                                                                       "INTMAX_WIDTH",
                                                                       "UINTMAX_MAX",
                                                                       "UINTMAX_WIDTH",
                                                                       "PTRDIFF_MIN",
                                                                       "PTRDIFF_MAX",
                                                                       "PTRDIFF_WIDTH",
                                                                       "SIG_ATOMIC_MIN",
                                                                       "SIG_ATOMIC_MAX",
                                                                       "SIG_ATOMIC_WIDTH",
                                                                       "SIZE_MAX",
                                                                       "SIZE_WIDTH",
                                                                       "WCHAR_MIN",
                                                                       "WCHAR_MAX",
                                                                       "WCHAR_WIDTH",
                                                                       "WINT_MIN",
                                                                       "WINT_MAX",
                                                                       "WINT_WIDTH",
                                                                       "INT8_C",
                                                                       "INT16_C",
                                                                       "INT32_C",
                                                                       "INT64_C",
                                                                       "UINT8_C",
                                                                       "UINT16_C",
                                                                       "UINT32_C",
                                                                       "UINT64_C",
                                                                       "INTMAX_C",
                                                                       "UINTMAX_C",
                                                                       "RSIZE_MAX",
                                                                       "rsize_t",
                                                                       "ptrdiff_t",
                                                                       "size_t",
                                                                       "max_align_t",
                                                                       "nullptr_t",
                                                                       "NULL",
                                                                       "offsetof",
                                                                       "unreachable",
                                                                       "errno",
                                                                       "errno_t",
                                                                       "wint_t",
                                                                       "wctype_t",
                                                                       "mbstate_t",
                                                                       "time_t",
                                                                       "va_list"});

// The entry points of a Windows program, and the functions of the C runtime that compiled code and
// every program use.
constexpr std::array kLinkedNames = std::to_array<std::string_view>(
    {"main", "wmain", "WinMain", "wWinMain", "DllMain", "mainCRTStartup", "wmainCRTStartup",
     "WinMainCRTStartup", "wWinMainCRTStartup", "memcpy", "memmove", "memset", "memcmp", "malloc",
     "calloc", "realloc", "free", "exit", "abort"});

// Whether the header cannot use the name even for a parameter.
[[nodiscard]] constexpr bool is_taken_by_language(std::string_view name) noexcept {
    return name.empty() || name.starts_with('_') || std::ranges::contains(kKeywords, name) ||
           std::ranges::contains(kStandardNames, name);
}

struct Returned {
    TypeKind value{};
    std::optional<CStatuses> statuses = std::nullopt;
};

// The status codes for an enum whose cases have no payload; none for another type.
[[nodiscard]] std::optional<CStatuses> statuses_of(const Module& module, TypeId error) {
    const Type& type = module.types.get(error);
    if (type.kind != TypeKind::enumeration) {
        return std::nullopt;
    }
    const std::vector<Case>& cases = module.enums[type.enumeration.index].cases;
    if (cases.size() >= std::numeric_limits<std::int32_t>::max() ||
        !std::ranges::all_of(cases, &std::vector<TypeId>::empty, &Case::payloads)) {
        return std::nullopt;
    }
    CStatuses made{.error = type.enumeration, .errors = {}};
    std::int32_t next = kStatusSuccess + 1;
    for (const Case& one : cases) {
        made.errors.push_back({.name = one.name, .status = next++});
    }
    made.invalid_argument = next;
    return made;
}

// The IR does not mark a Result, so this goes by its shape; lowering exports no function that
// returns another enum.
[[nodiscard]] std::optional<Returned> returned_by(const Module& module, const Function& function) {
    const Type& type = module.types.get(function.result_type);
    if (is_integer(type.kind) || type.kind == TypeKind::void_type) {
        return Returned{.value = type.kind};
    }
    if (type.kind != TypeKind::enumeration) {
        return std::nullopt;
    }
    const std::vector<Case>& cases = module.enums[type.enumeration.index].cases;
    if (cases.size() != 2 || cases[kResultOk].payloads.size() > 1 ||
        cases[kResultErr].payloads.size() != 1) {
        return std::nullopt;
    }
    Returned made{.value = TypeKind::void_type,
                  .statuses = statuses_of(module, cases[kResultErr].payloads.front())};
    if (!cases[kResultOk].payloads.empty()) {
        made.value = module.types.get(cases[kResultOk].payloads.front()).kind;
        if (!is_integer(made.value)) {
            return std::nullopt;
        }
    }
    return made.statuses ? std::optional{std::move(made)} : std::nullopt;
}

// Gives each parameter its name in C.
class Names {
public:
    Names(const std::vector<std::string_view>& written, bool out) {
        for (const std::string_view name : written) {
            written_.emplace(name);
        }
        if (out) {
            used_.emplace("out");
        }
    }

    [[nodiscard]] std::string name(std::string_view written, bool view, std::size_t place) {
        std::string name{written};
        if (is_taken_by_language(name) || !is_free(name, view, used_)) {
            next_ = std::max(next_, place);
            // It leaves a name that was written to the parameter that has it.
            name = std::format("arg{}", next_++);
            while (!is_free(name, view, used_) || !is_free(name, view, written_)) {
                name = std::format("arg{}", next_++);
            }
        }
        if (view) {
            used_.insert(name + "_len");
        }
        used_.insert(name);
        return name;
    }

private:
    [[nodiscard]] static bool is_free(const std::string& name, bool view,
                                      const std::set<std::string>& used) {
        return !used.contains(name) && !(view && used.contains(name + "_len"));
    }

    std::set<std::string> written_;
    std::set<std::string> used_;
    std::size_t next_{};  // the least number that no parameter has
};

}  // namespace

bool is_reserved_c_name(std::string_view name) noexcept {
    // std would clash with the namespace of a C++ host.
    return is_taken_by_language(name) || name == "std" || name.starts_with("nex_rt_") ||
           std::ranges::contains(kLinkedNames, name);
}

std::expected<CSignature, std::string> c_signature(const Module& module, const Export& exported) {
    if (exported.function.index >= module.functions.size()) {
        return std::unexpected{"the function is not there"};
    }
    const Function& function = module.functions[exported.function.index];
    std::optional<Returned> returned = returned_by(module, function);
    if (!returned) {
        return std::unexpected{"the result has no C type"};
    }
    const bool out = returned->statuses && returned->value != TypeKind::void_type;
    CSignature made{.name = exported.name,
                    .parameters = {},
                    .result = returned->statuses ? TypeKind::i32 : returned->value,
                    .statuses = std::move(returned->statuses)};

    std::vector<std::string_view> written;
    written.reserve(function.parameters.size());
    for (const SlotId parameter : function.parameters) {
        written.push_back(function.slots[parameter.index].name);
    }
    Names names{written, out};
    for (std::uint32_t at = 0; at < function.parameters.size(); ++at) {
        const Type& type = module.types.get(function.slots[function.parameters[at].index].type);
        const bool view =
            type.kind == TypeKind::view && module.types.get(type.element).kind == TypeKind::u8;
        if (!view && !is_integer(type.kind)) {
            return std::unexpected{std::format("parameter {} has no C type", at)};
        }
        if (view && !made.statuses) {
            return std::unexpected{"a view needs a status"};
        }
        std::string name = names.name(written[at], view, at);
        if (!view) {
            made.parameters.push_back({.kind = CParameterKind::value,
                                       .type = type.kind,
                                       .name = std::move(name),
                                       .source = at});
            continue;
        }
        made.parameters.push_back(
            {.kind = CParameterKind::view_data, .type = TypeKind::u8, .name = name, .source = at});
        made.parameters.push_back({.kind = CParameterKind::view_length,
                                   .type = TypeKind::usize,
                                   .name = name + "_len",
                                   .source = at});
    }
    if (out) {
        made.parameters.push_back(
            {.kind = CParameterKind::out, .type = returned->value, .name = "out"});
    }
    return made;
}

}  // namespace nex::ir
