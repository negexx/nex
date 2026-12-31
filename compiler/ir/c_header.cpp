#include "ir/c_header.hpp"

#include "ir/c_signature.hpp"
#include "ir/ir.hpp"

#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace nex::ir {
namespace {

// What follows the marker line: the includes, and what holds for every function.
constexpr std::string_view kPreamble{R"(#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * Link the host with this library and with nex_rt.lib.
 *
 * A function with a status returns 0 for success, and only then writes *out, if it has an out. A
 * status from 1 is an error case, by its place in the list. The status after the last case is an
 * invalid argument: a null out, a null view with a length, or a length above PTRDIFF_MAX. The
 * order and number of the cases are part of the C contract: after a change, rebuild every host
 * against the new header, or it misreads a status.
 *
 * The caller gives each view, a pointer and a length, as a readable range that no thread changes
 * during the call, and out as an aligned, writable object that is not shared and is apart from the
 * views. Breaking this is undefined behaviour. No pointer is kept after the call.
 *
 * A trap ends the process, in a function with or without a status: nothing unwinds into C and
 * nothing after the call runs. A stack overflow is a crash and not a trap, and a handler of
 * the host may see it.
 */

#ifdef __cplusplus
extern "C" {
#endif
)"};

constexpr std::string_view kEnd{R"(
#ifdef __cplusplus
}
#endif
)"};

// The result and the parameters of a signature are integers, or void for a result.
[[nodiscard]] constexpr std::string_view c_type(TypeKind kind) noexcept {
    switch (kind) {
        case TypeKind::void_type:
            return "void";
        case TypeKind::i8:
            return "int8_t";
        case TypeKind::i16:
            return "int16_t";
        case TypeKind::i32:
            return "int32_t";
        case TypeKind::i64:
            return "int64_t";
        case TypeKind::u8:
            return "uint8_t";
        case TypeKind::u16:
            return "uint16_t";
        case TypeKind::u32:
            return "uint32_t";
        case TypeKind::u64:
            return "uint64_t";
        case TypeKind::isize:
            return "ptrdiff_t";
        case TypeKind::usize:
            return "size_t";
        default:
            break;
    }
    std::unreachable();
}

[[nodiscard]] std::string declared(const CParameter& parameter) {
    const std::string_view type = c_type(parameter.type);
    switch (parameter.kind) {
        case CParameterKind::value:
        case CParameterKind::view_length:
            return std::format("{} {}", type, parameter.name);
        case CParameterKind::view_data:
            return std::format("const {} *{}", type, parameter.name);
        case CParameterKind::out:
            return std::format("{} *{}", type, parameter.name);
    }
    std::unreachable();
}

// The names in a comment are identifiers of Nex, which are ASCII letters, digits and underscores,
// so none of them can end it.
[[nodiscard]] std::string status_comment(const CSignature& signature, const CStatuses& statuses) {
    std::string made = std::format("/*\n * {} returns a status:\n *   {}  success\n",
                                   signature.name, kStatusSuccess);
    for (const CError& error : statuses.errors) {
        made += std::format(" *   {}  {}\n", error.status, error.name);
    }
    made += std::format(" *   {}  invalid argument\n */\n", statuses.invalid_argument);
    return made;
}

[[nodiscard]] std::string prototype(const CSignature& signature) {
    std::string parameters;
    for (const CParameter& parameter : signature.parameters) {
        if (!parameters.empty()) {
            parameters += ", ";
        }
        parameters += declared(parameter);
    }
    return std::format("{} {}({});\n", c_type(signature.result), signature.name,
                       parameters.empty() ? "void" : parameters);
}

}  // namespace

std::string c_header(const Module& module) {
    std::string made = std::format("{}\n{}", kCHeaderMarker, kPreamble);
    for (const Export& exported : module.exports) {
        // A sound module has a signature for every export.
        const CSignature signature = c_signature(module, exported).value();
        made += '\n';
        if (signature.statuses) {
            made += status_comment(signature, *signature.statuses);
        }
        made += prototype(signature);
    }
    made += kEnd;
    return made;
}

}  // namespace nex::ir
