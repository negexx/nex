// The text of the resolver's diagnostics, written from what the lookups kept (pending.hpp).
// Internal to nex_names.
#pragma once

#include "names/pending.hpp"
#include "support/diagnostic.hpp"

#include <cstddef>

namespace nex::names::detail {

struct Context;

// The message of a pending diagnostic. Each is the text that the code which found it used to build
// at once.
[[nodiscard]] Diagnostic format_pending(const Context& context, const Pending& pending);

// The note that counts the diagnostics that the limit leaves out, at the first of them.
[[nodiscard]] Diagnostic not_reported_note(std::size_t left_out, const Location& first_left_out);

}  // namespace nex::names::detail
