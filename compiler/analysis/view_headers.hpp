// Views in declarations and written types (slice 8, ADR 0017 and ADR 0019): NX0208 for a view
// where none may be, and NX0206 for a result whose origin is missing or wrong. Internal to
// nex_analysis.
#pragma once

namespace nex::analysis::detail {

struct Context;

// Judges the signatures, the fields, the payloads and the targets of aliases and impls, whose types
// are declared and whose type arguments are checked: what is reported there already is not reported
// again. A report rejects the signatures. Records the origin of each signature that is right.
void check_view_headers(Context& context);

// Judges the types that are written in bodies and on constants, and those that constants without an
// annotation have, once the bodies are typed. The signatures have been accepted.
void check_written_views(Context& context);

}  // namespace nex::analysis::detail
