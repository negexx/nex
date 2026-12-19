// Identifiers and module paths: what may name a package, and how a source file's path under the
// source root becomes the path of its module.
#pragma once

#include "support/diagnostic.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace nex::names {

// An ASCII name that the lexer reads as exactly one ident token: not a keyword, a reserved word or
// "_".
[[nodiscard]] bool is_identifier(std::string_view text);

// "network/http.nex" -> "network.http". nullopt when the path does not end in ".nex"
// (case-sensitive) or a segment is not an identifier.
[[nodiscard]] std::optional<std::string> module_path_of(std::string_view relative_path);

// The NX0306 diagnostic, PathOnly at display_path.
[[nodiscard]] Diagnostic not_a_module_path(std::string_view display_path);

}  // namespace nex::names
