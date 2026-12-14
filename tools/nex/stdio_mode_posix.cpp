#include "nex/stdio_mode.hpp"

#include <csignal>

namespace nex {

// POSIX streams have no text mode: each LF is written as one LF, so there is nothing to change for
// the mode. What this does instead is the other thing a write needs here: with the default
// disposition, a write to a pipe whose reader has gone raises SIGPIPE and kills the process before
// main can return its failure status. Ignoring the signal makes that write fail with EPIPE, which
// the caller reports as an internal failure. False when the disposition cannot be set.
bool use_binary_mode(StandardStream /*stream*/) noexcept {
    return std::signal(SIGPIPE, SIG_IGN) != SIG_ERR;
}

}  // namespace nex
