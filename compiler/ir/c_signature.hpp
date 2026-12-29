// What a C program sees of an exported function (ADR 0035): the parameters, the result and the
// status codes. The writer of the C header and the backend both read it, so that the two cannot
// disagree, and it knows nothing of LLVM.
#pragma once

#include "ir/ir.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nex::ir {

// view_data and view_length are the two halves of one View<u8>, in that order. out: where the
// value of a function with a status goes.
enum class CParameterKind : std::uint8_t { value, view_data, view_length, out };

struct CParameter {
    CParameterKind kind{};
    // The integer that is passed or, of view_data and out, the one that is pointed to.
    TypeKind type{};
    // Unique in the signature, and a name that C and C++ take.
    std::string name;
    // The parameter of the function that it is, or is a half of: a place in Function::parameters.
    // None of out.
    std::optional<std::uint32_t> source = std::nullopt;
};

inline constexpr std::int32_t kStatusSuccess = 0;

struct CError {
    std::string name;  // of the case
    std::int32_t status{};
};

// The other status codes of a function that throws. invalid_argument follows those of the errors.
struct CStatuses {
    EnumId error{};
    std::vector<CError> errors;  // in the order of the cases, the first being 1
    std::int32_t invalid_argument{};
};

struct CSignature {
    std::string name;
    std::vector<CParameter> parameters;
    TypeKind result{};  // i32 for a status, or else the integer or void of the function
    std::optional<CStatuses> statuses = std::nullopt;  // none for a function that does not throw
};

// Whether C code, the C runtime or nex_rt may need the name for something else, so that no export
// can have it. Another name of the C runtime is not found here.
[[nodiscard]] bool is_reserved_c_name(std::string_view name) noexcept;

// The signature, or why the function has none. A parameter has its own name, and the length of a
// view that name with "_len"; where C cannot take one, or an earlier parameter or `out` has it,
// the parameter is argN, N being its place or, if that is used too, a later number. The
// declarations of the module and the signatures of its functions must be sound, as verify finds
// them before it asks this.
[[nodiscard]] std::expected<CSignature, std::string> c_signature(const Module& module,
                                                                 const Export& exported);

}  // namespace nex::ir
