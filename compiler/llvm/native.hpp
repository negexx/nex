// The interface of the native backend (slice 10). No LLVM type appears here, so the driver can
// include it without LLVM's headers.
#pragma once

#include <cstdint>

namespace nex::native {

// How a program is built: debug without optimization, release with it.
enum class Profile : std::uint8_t { debug, release };

}  // namespace nex::native
