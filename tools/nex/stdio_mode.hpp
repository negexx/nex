// Standard output and standard error in binary mode. Windows text mode writes each LF as CR LF,
// which would change the bytes of the JSON document that nex check --json writes.
#pragma once

namespace nex {

// Sets standard output and standard error to binary mode, so that the bytes written are the bytes
// given. False when the mode cannot be set. Process-wide: call it once, before any output.
[[nodiscard]] bool use_binary_standard_streams() noexcept;

}  // namespace nex
