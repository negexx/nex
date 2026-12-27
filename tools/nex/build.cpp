#include "nex/build.hpp"

#include "nex/backend.hpp"
#include "nex/check.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace nex {

namespace {

// Both refusals are about the command and not about the source, as a usage error is.
constexpr int kRefusedStatus = 2;

}  // namespace

CheckRun run_build(std::span<const std::string_view> /*args*/, std::uintmax_t /*limit*/) {
    const std::string_view reason =
        backend_available()
            ? "nex: build is not available yet\n"
            : "nex: build needs the native backend: configure with NEX_ENABLE_LLVM=ON\n";
    return CheckRun{.status = kRefusedStatus, .out = {}, .err = std::string{reason}};
}

}  // namespace nex
