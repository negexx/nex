// JSON rendering of diagnostics: the document that docs/contracts/diagnostics-json.md and
// docs/contracts/diagnostics.schema.json describe. Pure: it reads the map and the diagnostics and
// returns text.
#pragma once

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <span>
#include <string>

namespace nex {

// The document for schema version 1: the diagnostics in order, each with its code, severity,
// message, primary location, related locations and help. A span that does not resolve has a null
// path and a null range. The text ends with one LF. Every string is valid UTF-8 and valid JSON:
// each ill-formed byte is written as U+FFFD, and each ASCII control character is escaped.
// Time is linear in bytes processed plus one resolve per span. Extra space is constant
// apart from the returned string.
[[nodiscard]] std::string render_json(const SourceMap& map,
                                      std::span<const Diagnostic> diagnostics);

}  // namespace nex
