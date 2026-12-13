// Text rendering of diagnostics in the style of rustc. Each diagnostic is a header, then its
// primary location, then each related location as a note, then its help. The golden tests in
// tests/unit/text_render_test.cpp pin the exact layout.
#pragma once

#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <span>
#include <string>

namespace nex {

// Renders the diagnostics in order. Diagnostics are separated by one blank line, and the output
// ends with one LF. No line ends in whitespace. An empty list renders "". A location that cannot be
// shown renders its arrow line with the reason, and no snippet.
[[nodiscard]] std::string render_text(const SourceMap& map,
                                      std::span<const Diagnostic> diagnostics);

}  // namespace nex
