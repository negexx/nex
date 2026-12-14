// The syntax diagnostic codes of the front end. NX0102 and NX0103 have rows in
// docs/contracts/diagnostic-codes.md. The row of NX0104 is added in step 4a of the slice 3 plan.
// They are built here with DiagnosticCode::code<N>(), so the list in support/diagnostic.hpp stays
// as it is.
#pragma once

#include "support/diagnostic.hpp"

namespace nex {

// A token that cannot continue the parse.
inline constexpr DiagnosticCode kUnexpectedToken = DiagnosticCode::code<102>();
// An expression statement that is not a call, a call with ? or catch, or a match.
inline constexpr DiagnosticCode kExpressionStatement = DiagnosticCode::code<103>();
// A limit of this compiler, not a rule of the language: constructs nested too deep.
inline constexpr DiagnosticCode kNestingTooDeep = DiagnosticCode::code<104>();

}  // namespace nex
