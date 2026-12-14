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
// ends with one LF. Trailing spaces and tabs are dropped from every printed line, including the
// trailing blanks of message, help and path text. An empty list renders "". A location that cannot
// be shown renders its arrow line with the reason, and no snippet.
//
// Message, help, related message and path text are sanitised: each ill-formed byte, each C0 and C1
// control (tab, line feed and carriage return included), DEL, and each bidi control becomes one
// U+FFFD. So a line feed in them stays on one line. A source line gets the same treatment, except
// that a tab stays a tab. A span far into a long line shows a window of at most 240 cells of that
// line, with three dots where cells are left out, and its carets sit under the window's cells.
//
// Time is linear in bytes processed plus one resolve per span. The source window has a
// fixed byte bound. Extra space beyond the result is linear in the largest related list.
[[nodiscard]] std::string render_text(const SourceMap& map,
                                      std::span<const Diagnostic> diagnostics);

}  // namespace nex
