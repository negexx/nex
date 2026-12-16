// The syntax diagnostic codes of the front end. Each has a row in
// docs/contracts/diagnostic-codes.md. They are built here with DiagnosticCode::code<N>(), so the
// list in support/diagnostic.hpp stays as it is.
#pragma once

#include "support/diagnostic.hpp"

namespace nex {

// A token that cannot continue the parse.
inline constexpr DiagnosticCode kUnexpectedToken = DiagnosticCode::code<102>();
// An expression statement that is not a call, a call with ? or catch, or a match.
inline constexpr DiagnosticCode kExpressionStatement = DiagnosticCode::code<103>();
// A limit of this compiler, not a rule of the language: constructs nested too deep.
inline constexpr DiagnosticCode kNestingTooDeep = DiagnosticCode::code<104>();
// Not an error of the source: the note that says how many diagnostics were not reported.
inline constexpr DiagnosticCode kErrorsNotReported = DiagnosticCode::code<105>();

}  // namespace nex
