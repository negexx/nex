// Standard output and standard error in binary mode. Windows text mode writes each LF as CR LF,
// which would change the bytes of the JSON document that nex check --json writes.
#pragma once

namespace nex {

// The standard streams that nex writes to.
enum class StandardStream { output, error };

// Sets one standard stream to binary mode, so that the bytes written are the bytes given. False
// when the mode cannot be set, for example because the stream is closed. Call it before the stream
// is written. On POSIX there is no text mode; the call instead ignores SIGPIPE, so that a write to
// a closed pipe fails and is reported instead of ending the process.
[[nodiscard]] bool use_binary_mode(StandardStream stream) noexcept;

}  // namespace nex
