// The diagnostic codes of the type checker (slice 5 spec, Typing rules; plan decision D1). They
// are built with DiagnosticCode::code<N>(), so the list in support/diagnostic.hpp stays as it is.
#pragma once

#include "support/diagnostic.hpp"

namespace nex::analysis::detail {

// Ownership (slice 8): an edit or a move of an owner while a binding that holds a view of it is
// live, and a read of it while a ViewMut of it is.
inline constexpr DiagnosticCode kViewedOwner = DiagnosticCode::code<201>();
inline constexpr DiagnosticCode kReadUnderViewMut = DiagnosticCode::code<209>();
// A view that outlives what it views.
inline constexpr DiagnosticCode kOutlivedOwner = DiagnosticCode::code<202>();
// A use of a value after it was moved, and a move of what the same statement lends.
inline constexpr DiagnosticCode kUseAfterMove = DiagnosticCode::code<203>();
// An edit of what the same statement lends, or two arguments of one root with an edit among them.
inline constexpr DiagnosticCode kConflictingAccess = DiagnosticCode::code<204>();
// A returned view of a parameter or a receiver that is not the origin of the result.
inline constexpr DiagnosticCode kOtherOrigin = DiagnosticCode::code<205>();
// A ViewMut result whose origin cannot be edited, an edit of a place that is not mutable, and a
// view where none may be, or a parameter that is a view in a mode that it cannot have.
inline constexpr DiagnosticCode kReturnedOrigin = DiagnosticCode::code<206>();
inline constexpr DiagnosticCode kImmutablePlace = DiagnosticCode::code<207>();
inline constexpr DiagnosticCode kHeldView = DiagnosticCode::code<208>();
// A part of a value moved out of it, and a move of what the function does not own.
inline constexpr DiagnosticCode kPartialMove = DiagnosticCode::code<210>();
inline constexpr DiagnosticCode kMoveOfBorrowed = DiagnosticCode::code<211>();
// An `edit` marker on an argument that is not lent for change (ADR 0054). A code of the ownership
// group, which the type checker gives once it knows the callee.
inline constexpr DiagnosticCode kBadMarker = DiagnosticCode::code<212>();
// Three codes of name resolution, for the lookups and declarations that it left to the checker.
inline constexpr DiagnosticCode kUnresolvedName = DiagnosticCode::code<301>();
inline constexpr DiagnosticCode kPrivateName = DiagnosticCode::code<302>();
inline constexpr DiagnosticCode kDuplicateName = DiagnosticCode::code<303>();
// A public signature names a type that its callers cannot name (ADR 0041). A code of the names
// group, which needs the types.
inline constexpr DiagnosticCode kUnnameableType = DiagnosticCode::code<307>();
inline constexpr DiagnosticCode kTypeMismatch = DiagnosticCode::code<401>();
inline constexpr DiagnosticCode kNonExhaustive = DiagnosticCode::code<402>();
inline constexpr DiagnosticCode kBadConversion = DiagnosticCode::code<403>();
inline constexpr DiagnosticCode kBadOperand = DiagnosticCode::code<404>();
inline constexpr DiagnosticCode kCannotInfer = DiagnosticCode::code<405>();
inline constexpr DiagnosticCode kBadIndex = DiagnosticCode::code<406>();
inline constexpr DiagnosticCode kBadLiteral = DiagnosticCode::code<407>();
// A compiler limit, as NX0104 is.
inline constexpr DiagnosticCode kMatchTooLarge = DiagnosticCode::code<408>();
inline constexpr DiagnosticCode kBareNameArm = DiagnosticCode::code<409>();
inline constexpr DiagnosticCode kUnhandledResult = DiagnosticCode::code<501>();
inline constexpr DiagnosticCode kBadPropagate = DiagnosticCode::code<502>();
inline constexpr DiagnosticCode kBadThrow = DiagnosticCode::code<503>();
inline constexpr DiagnosticCode kBadReturn = DiagnosticCode::code<504>();
// A `from` case that shares its type, or whose type has a type parameter (ADR 0044).
inline constexpr DiagnosticCode kBadFrom = DiagnosticCode::code<505>();
// Generics and constraints (slice 6): a type argument that misses a constraint, one that holds a
// view, a method that a declared conformance lacks or has with another signature, and a
// conformance to Copy or Ordered.
inline constexpr DiagnosticCode kConstraintNotMet = DiagnosticCode::code<601>();
inline constexpr DiagnosticCode kViewTypeArgument = DiagnosticCode::code<602>();
inline constexpr DiagnosticCode kNotConforming = DiagnosticCode::code<603>();
inline constexpr DiagnosticCode kBuiltinConformance = DiagnosticCode::code<604>();
// A limit of this compiler, as NX0104 is: the instance step lists no more than kMaxInstances.
inline constexpr DiagnosticCode kInstanceLimit = DiagnosticCode::code<605>();
// No impl has a target with type arguments or an array (ADR 0022).
inline constexpr DiagnosticCode kExactImpl = DiagnosticCode::code<606>();
inline constexpr DiagnosticCode kNotConstant = DiagnosticCode::code<701>();
inline constexpr DiagnosticCode kConstantOverflow = DiagnosticCode::code<702>();
inline constexpr DiagnosticCode kAssertFalse = DiagnosticCode::code<703>();

}  // namespace nex::analysis::detail
