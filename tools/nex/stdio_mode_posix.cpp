#include "nex/stdio_mode.hpp"

namespace nex {

// POSIX streams have no text mode: each LF is written as one LF, so there is nothing to change.
bool use_binary_mode(StandardStream /*stream*/) noexcept { return true; }

}  // namespace nex
