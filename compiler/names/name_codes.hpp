// The diagnostic codes of packages, names and modules (slice 4 spec, Diagnostics). They are built
// with DiagnosticCode::code<N>(), so the list in support/diagnostic.hpp stays as it is.
#pragma once

#include "support/diagnostic.hpp"

namespace nex::names {

// A bad manifest or package.
inline constexpr DiagnosticCode kBadPackage = DiagnosticCode::code<3>();
// A name, member, import, case or attribute that does not exist.
inline constexpr DiagnosticCode kUnresolvedName = DiagnosticCode::code<301>();
// A private item, field or method used from another module.
inline constexpr DiagnosticCode kPrivateItem = DiagnosticCode::code<302>();
inline constexpr DiagnosticCode kDuplicateDeclaration = DiagnosticCode::code<303>();
inline constexpr DiagnosticCode kImportCycle = DiagnosticCode::code<304>();
// "std" is both a module of the package and the standard library.
inline constexpr DiagnosticCode kAmbiguousRoot = DiagnosticCode::code<305>();
// A source file whose path is not a module path.
inline constexpr DiagnosticCode kNotAModulePath = DiagnosticCode::code<306>();

}  // namespace nex::names
